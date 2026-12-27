export type ParamType = 'i' | 'f' | 's';
export type ReturnType = 'i' | 'f';

export interface PawnParam {
  type: ParamType;
  value: number | string;
}

export interface ClientOptions {
  timeoutMs?: number;
  verbose?: boolean;
  /** Optional authentication token matching PAWN_MOCKER_TOKEN on the server */
  token?: string;
}

export interface InvokeOptions {
  returnType?: ReturnType;
}

export interface SetVarOptions {
  maxLen?: number;
}

export interface NativeWriteSpec {
  /** 1-based Pawn parameter index to write into */
  param: number;
  type?: ParamType;
  value: number | string;
  /** Max buffer length (in cells, including NUL). Required for type 's' unless sizeParam is set. */
  maxLen?: number;
  /** 1-based Pawn parameter index holding buffer length. Required for type 's' unless maxLen is set. */
  sizeParam?: number;
}

export interface ConditionalMockRule {
  /** Expected arguments to match (index 0 = first param; null acts as wildcard) */
  args: Array<number | string | null>;
  returnValue?: number;
  returnType?: ReturnType;
  writes?: NativeWriteSpec[];
}

export interface MockNativeOptions {
  returnValue?: number;
  returnType?: ReturnType;
  writes?: NativeWriteSpec[];
  /** Conditional argument-matched rules evaluated in order before falling back to returnValue/writes */
  when?: ConditionalMockRule[];
  /** Maximum number of call log entries retained in the ring buffer (0 disables logging) */
  maxCallLog?: number;
  /** Types of parameters for decoding call logs (index 0 = first param) */
  paramTypes?: ParamType[];
}

export interface InvokeResponse {
  ok: true;
  name: string;
  return: number;
  id?: number;
}

export interface GetVarResponse<T = number | string> {
  ok: true;
  name: string;
  value: T;
  id?: number;
}

export interface NativeCallInfo {
  callCount: number;
  droppedCalls: number;
  maxCallLog: number;
  calls: Array<Array<number | string | null>>;
}

export type ArgMatcher = number | string | null | undefined | ((value: number | string | null) => boolean);

export declare class PlayerSimulator {
  readonly id: number;
  connect(): Promise<InvokeResponse>;
  disconnect(reason?: number): Promise<InvokeResponse>;
  spawn(): Promise<InvokeResponse>;
  death(killerid?: number, reason?: number): Promise<InvokeResponse>;
  say(text: string): Promise<InvokeResponse>;
  command(cmdtext: string): Promise<InvokeResponse>;
  isConnected(): boolean;
}

export declare class SampMockClient {
  host: string;
  port: number;
  timeoutMs: number;
  verbose: boolean;
  token: string | null;

  constructor(host?: string, port?: number, opts?: ClientOptions);

  isConnected(): boolean;
  connect(): Promise<void>;
  close(): void;

  invoke(name: string, params?: PawnParam[], options?: InvokeOptions): Promise<InvokeResponse>;

  getVar(name: string, type?: ParamType): Promise<GetVarResponse>;
  setVar(name: string, value: number | string, type?: ParamType, options?: SetVarOptions): Promise<{ ok: true; name: string }>;

  mockNative(name: string, options?: MockNativeOptions): Promise<{ ok: true; name: string; mocked: true }>;
  unmockNative(name: string): Promise<{ ok: true; name: string; mocked: false }>;

  getNativeCallInfo(name: string): Promise<NativeCallInfo>;
  getNativeCalls(name: string): Promise<Array<Array<number | string | null>>>;
  getNativeCallCount(name: string): Promise<number>;
  wasNativeCalled(name: string): Promise<boolean>;
  getLastNativeCall(name: string): Promise<Array<number | string | null> | null>;
  hasNativeCallMatching(name: string, expectedArgs: ArgMatcher[]): Promise<boolean>;
  clearNativeCalls(name: string): Promise<{ ok: true; name: string }>;
  resetMocks(): Promise<{ ok: true }>;

  player(playerid: number): PlayerSimulator;
  ping(): Promise<{ ok: true; pong: true }>;
}

export declare const P: {
  int(value: number): PawnParam;
  float(value: number): PawnParam;
  str(value: string): PawnParam;
};
