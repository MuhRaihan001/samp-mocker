#include "socket_server.h"
#include "globals.h"
#include "handlers.h"
#include "../json.hpp"

#include <string>

#ifdef _WIN32
  #include <winsock2.h>
  #ifdef _MSC_VER
    #pragma comment(lib, "ws2_32.lib")
  #endif
  typedef int socklen_t;
  typedef SOCKET SocketHandle;
  static const SocketHandle INVALID_SOCKET_HANDLE = INVALID_SOCKET;
#else
  #include <cerrno>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <fcntl.h>
  #define closesocket close
  typedef int SocketHandle;
  static const SocketHandle INVALID_SOCKET_HANDLE = -1;
#endif

#ifdef MSG_NOSIGNAL
  static const int kSendFlags = MSG_NOSIGNAL;
#else
  static const int kSendFlags = 0;
#endif

using json = nlohmann::json;

static SocketHandle g_listenSocket = INVALID_SOCKET_HANDLE;
static SocketHandle g_clientSocket = INVALID_SOCKET_HANDLE;
static std::string g_recvBuffer;
static std::string g_sendBuffer;

static void SetNonBlocking(SocketHandle sock) {
#ifdef _WIN32
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);
#else
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#endif
}

static bool IsWouldBlockError() {
#ifdef _WIN32
    int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS;
#endif
}

static int GetLastSocketError() {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static void DisconnectClient(const char *reason, int errCode = 0) {
    if (g_clientSocket != INVALID_SOCKET_HANDLE) {
        closesocket(g_clientSocket);
        g_clientSocket = INVALID_SOCKET_HANDLE;
    }
    g_recvBuffer.clear();
    g_sendBuffer.clear();
    if (logprintf) {
        if (errCode != 0) {
            logprintf("[PAWN-MOCKER] Node client disconnected (%s: %d)", reason, errCode);
        } else {
            logprintf("[PAWN-MOCKER] Node client disconnected (%s)", reason);
        }
    }
}

static void FlushSendBuffer() {
    while (g_clientSocket != INVALID_SOCKET_HANDLE && !g_sendBuffer.empty()) {
        int sent = send(g_clientSocket, g_sendBuffer.data(), (int)g_sendBuffer.size(), kSendFlags);
        if (sent > 0) {
            g_sendBuffer.erase(0, (size_t)sent);
        } else if (sent == 0) {
            DisconnectClient("connection closed during send");
            break;
        } else {
            if (IsWouldBlockError()) {
                // Socket send buffer is full; retry on the next ProcessTick().
                break;
            }
            DisconnectClient("send error", GetLastSocketError());
            break;
        }
    }
}

static void SendResponse(const json &response) {
    if (g_clientSocket == INVALID_SOCKET_HANDLE) return;

    std::string serialized = response.dump(-1, ' ', false, json::error_handler_t::replace);
    if (g_sendBuffer.size() + serialized.size() + 1 > MAX_SEND_BUFFER) {
        DisconnectClient("send buffer limit exceeded");
        return;
    }

    g_sendBuffer.append(serialized);
    g_sendBuffer.push_back('\n');
    FlushSendBuffer();
}

bool InitListenSocket(int port) {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    g_listenSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listenSocket == INVALID_SOCKET_HANDLE) {
        if (logprintf) {
            logprintf("[PAWN-MOCKER] failed to create socket connection (socket() error)");
        }
        return false;
    }

    int opt = 1;
    setsockopt(g_listenSocket, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons((unsigned short)port);

    if (bind(g_listenSocket, (sockaddr *)&addr, sizeof(addr)) != 0) {
        if (logprintf) {
            logprintf("[PAWN-MOCKER] bind to 127.0.0.1:%d failed, port already used", port);
        }
        closesocket(g_listenSocket);
        g_listenSocket = INVALID_SOCKET_HANDLE;
        return false;
    }

    if (listen(g_listenSocket, 1) != 0) {
        if (logprintf) {
            logprintf("[PAWN-MOCKER] listen() failed at %d", port);
        }
        closesocket(g_listenSocket);
        g_listenSocket = INVALID_SOCKET_HANDLE;
        return false;
    }

    SetNonBlocking(g_listenSocket);

    return true;
}

void CloseSockets() {
    if (g_clientSocket != INVALID_SOCKET_HANDLE) {
        closesocket(g_clientSocket);
        g_clientSocket = INVALID_SOCKET_HANDLE;
    }
    if (g_listenSocket != INVALID_SOCKET_HANDLE) {
        closesocket(g_listenSocket);
        g_listenSocket = INVALID_SOCKET_HANDLE;
    }
    g_recvBuffer.clear();
    g_sendBuffer.clear();
#ifdef _WIN32
    WSACleanup();
#endif
}

static void AcceptNewConnection() {
    if (g_listenSocket == INVALID_SOCKET_HANDLE) return;

    sockaddr_in clientAddr{};
    socklen_t len = sizeof(clientAddr);
    SocketHandle newSock = accept(g_listenSocket, (sockaddr *)&clientAddr, &len);
    if (newSock == INVALID_SOCKET_HANDLE) return;

    SetNonBlocking(newSock);
    if (g_clientSocket != INVALID_SOCKET_HANDLE) {
        closesocket(g_clientSocket);
        if (logprintf) {
            logprintf("[PAWN-MOCKER] new Node client connected, replacing stale connection");
        }
    } else if (logprintf) {
        logprintf("[PAWN-MOCKER] Node client connected");
    }
    g_clientSocket = newSock;
    g_recvBuffer.clear();
    g_sendBuffer.clear();
}

static bool ConstantTimeEquals(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); i++) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static void ProcessLine(const std::string &line) {
    if (line.empty()) return;

    json cmd;
    try {
        cmd = json::parse(line);
    } catch (const std::exception &) {
        // Reject non-JSON traffic immediately (e.g., cross-protocol HTTP POST from a browser)
        // so subsequent lines in the same stream (such as an HTTP body) are never processed.
        DisconnectClient("invalid JSON frame");
        return;
    }

    if (!cmd.is_object()) {
        DisconnectClient("non-object JSON frame");
        return;
    }

    if (!g_authToken.empty()) {
        bool authorized = cmd.contains("token") && cmd["token"].is_string() &&
            ConstantTimeEquals(cmd["token"].get<std::string>(), g_authToken);
        if (!authorized) {
            json errResp;
            errResp["error"] = "unauthorized: invalid or missing token";
            if (cmd.contains("id")) {
                errResp["id"] = cmd["id"];
            }
            SendResponse(errResp);
            return;
        }
    }

    json response;
    try {
        response = Dispatch(cmd);
    } catch (const std::exception &e) {
        response = json::object();
        response["error"] = std::string("dispatch error: ") + e.what();
    }
    if (cmd.contains("id")) {
        response["id"] = cmd["id"];
    }

    SendResponse(response);
}

static size_t DrainBufferedLines(size_t budget) {
    size_t processed = 0;
    size_t pos = 0;

    while (g_clientSocket != INVALID_SOCKET_HANDLE &&
           processed < budget &&
           (pos = g_recvBuffer.find('\n')) != std::string::npos) {
        std::string line = g_recvBuffer.substr(0, pos);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        g_recvBuffer.erase(0, pos + 1);
        if (!line.empty()) {
            ProcessLine(line);
            processed++;
        }
    }
    return processed;
}

void PollSocket() {
    AcceptNewConnection();

    if (g_clientSocket == INVALID_SOCKET_HANDLE) {
        return;
    }

    FlushSendBuffer();
    if (g_clientSocket == INVALID_SOCKET_HANDLE) {
        return;
    }

    const size_t maxRequests = (g_maxRequestsPerTick > 0) ? g_maxRequestsPerTick : 1;
    size_t processed = DrainBufferedLines(maxRequests);

    char buf[4096];
    while (g_clientSocket != INVALID_SOCKET_HANDLE && processed < maxRequests) {
        int n = recv(g_clientSocket, buf, sizeof(buf), 0);

        if (n > 0) {
            if (g_recvBuffer.size() + (size_t)n > MAX_RECV_BUFFER) {
                DisconnectClient("recv buffer limit exceeded");
                break;
            }
            g_recvBuffer.append(buf, (size_t)n);

            processed += DrainBufferedLines(maxRequests - processed);
        } else if (n == 0) {
            bool hadBufferedData = !g_recvBuffer.empty();
            DisconnectClient(hadBufferedData ? "connection closed with unread data" : "connection closed");
            break;
        } else {
            if (!IsWouldBlockError()) {
                DisconnectClient("forced error", GetLastSocketError());
            }
            break;
        }
    }

    FlushSendBuffer();
}
