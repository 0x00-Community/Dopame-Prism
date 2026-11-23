export interface Disposable {
  dispose(): void
}

export class Disposer implements Disposable {
  #releases: Array<() => void> = []
  #disposed = false

  get disposed(): boolean {
    return this.#disposed
  }

  add<T>(value: T, release: (v: T) => void): T {
    this.defer(() => release(value))
    return value
  }

  defer(fn: () => void): void {
    if (this.#disposed) release(fn)
    else this.#releases.push(fn)
  }

  dispose(): void {
    if (this.#disposed) return
    this.#disposed = true
    const releases = this.#releases
    this.#releases = []
    for (let i = releases.length - 1; i >= 0; i--) release(releases[i]!)
  }
}

function release(fn: () => void): void {
  try {
    fn()
  } catch (error) {
    console.log(`[dispose] ${error instanceof Error ? error.message : String(error)}`)
  }
}
