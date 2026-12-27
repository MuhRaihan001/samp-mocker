export type ParamType = 'i' | 'f' | 's';
export type ReturnType = 'i' | 'f';

export interface PawnParam {
  type: ParamType;
  value: number | string;
}

export interface ClientOptions {
  timeoutMs?: number;
  verbose?: boolean;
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

export interface MockNativeOptions {
  returnValue?: number;
  returnType?: ReturnType;
  writes?: NativeWriteSpec[];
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

export declare class SampMockClient {
  host: string;
  port: number;
  timeoutMs: number;
  verbose: boolean;

  constructor(host?: string, port?: number, opts?: ClientOptions);

  connect(): Promise<void>;
  close(): void;

  invoke(name: string, params?: PawnParam[], options?: InvokeOptions): Promise<InvokeResponse>;

  getVar(name: string, type?: ParamType): Promise<GetVarResponse>;
  setVar(name: string, value: number | string, type?: ParamType, options?: SetVarOptions): Promise<{ ok: true; name: string }>;

  mockNative(name: string, options?: MockNativeOptions): Promise<{ ok: true; name: string; mocked: true }>;
  unmockNative(name: string): Promise<{ ok: true; name: string; mocked: false }>;

  getNativeCalls(name: string): Promise<Array<Array<number | string | null>>>;
  clearNativeCalls(name: string): Promise<{ ok: true; name: string }>;
  resetMocks(): Promise<{ ok: true }>;

  ping(): Promise<{ ok: true; pong: true }>;
}

export declare const P: {
  int(value: number): PawnParam;
  float(value: number): PawnParam;
  str(value: string): PawnParam;
};
