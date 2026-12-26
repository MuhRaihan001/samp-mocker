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

export interface AmxTargetOptions {
  amxIndex?: number;
}

export interface InvokeOptions extends AmxTargetOptions {
  returnType?: ReturnType;
}

export interface SetVarOptions extends AmxTargetOptions {
  maxLen?: number;
}

export interface NativeWriteSpec {
  /** 1-based Pawn parameter index to write into */
  param: number;
  type?: ParamType;
  value: number | string;
  /** Optional explicit max buffer length (in cells, including null terminator) for string writes */
  maxLen?: number;
  /** Optional 1-based Pawn parameter index that holds the destination buffer length */
  sizeParam?: number;
}

export interface MockStepSpec {
  returnValue?: number;
  returnType?: ReturnType;
  writes?: NativeWriteSpec[];
}

export interface MockNativeOptions extends MockStepSpec, AmxTargetOptions {
  /** Sequential responses consumed one per call before falling back to returnValue/writes */
  sequence?: Array<number | MockStepSpec>;
  /** Types of parameters for decoding call logs (index 0 = first param) */
  paramTypes?: ParamType[];
}

export interface SpyNativeOptions extends AmxTargetOptions {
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

export interface AmxInfo {
  index: number;
  natives: number;
  isDefault: boolean;
}

export interface ListAmxResponse {
  ok: true;
  count: number;
  amx: AmxInfo[];
  id?: number;
}

export interface ConfigResponse {
  ok: true;
  maxRecvBuffer: number;
  serverPort: number;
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
  trigger(name: string, params?: PawnParam[], options?: InvokeOptions): Promise<InvokeResponse>;
  mockCallback(name: string, params?: PawnParam[], options?: InvokeOptions): Promise<InvokeResponse>;

  getVar(name: string, type?: ParamType, options?: AmxTargetOptions): Promise<GetVarResponse>;
  setVar(name: string, value: number | string, type?: ParamType, options?: SetVarOptions): Promise<{ ok: true; name: string }>;

  mockNative(name: string, options?: MockNativeOptions): Promise<{ ok: true; name: string; mocked: true }>;
  spyNative(name: string, options?: SpyNativeOptions): Promise<{ ok: true; name: string; spied: true; mocked: false }>;
  unmockNative(name: string, options?: AmxTargetOptions): Promise<{ ok: true; name: string; mocked: false }>;

  getNativeCalls(name: string, options?: AmxTargetOptions): Promise<Array<Array<number | string | null>>>;
  clearNativeCalls(name: string, options?: AmxTargetOptions): Promise<{ ok: true; name: string }>;
  resetMocks(options?: AmxTargetOptions): Promise<{ ok: true }>;

  listAmx(): Promise<ListAmxResponse>;
  ping(): Promise<{ ok: true; pong: true }>;
  setConfig(options?: { maxRecvBuffer?: number }): Promise<ConfigResponse>;
  getConfig(): Promise<ConfigResponse>;
}

export declare const P: {
  int(value: number): PawnParam;
  float(value: number): PawnParam;
  str(value: string): PawnParam;
};
