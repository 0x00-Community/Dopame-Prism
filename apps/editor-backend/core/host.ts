export interface ChildExit {
  readonly code: number | null
  readonly signal: string | null
}

export interface ChildOutput {
  stdout(chunk: Uint8Array): void
  stderr(chunk: Uint8Array): void
}

export interface NativeChild {
  readonly pid: number | undefined
  readonly exited: Promise<ChildExit>
  write(bytes: Uint8Array): void
  closeStdin(): void
  kill(signal: 'SIGTERM' | 'SIGKILL'): void
}

export interface BackendHost {
  readonly runtime: string
  readonly pid: number
  readonly platform: string
  readonly dataDir: string
  readonly worker: string | null
  spawn(binary: string, args: readonly string[], output: ChildOutput): Promise<NativeChild>
}

export interface Backend {
  fetch(request: Request): Promise<Response>
  shutdown(): Promise<void>
}
