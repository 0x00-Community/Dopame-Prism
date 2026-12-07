// Recovery passes after image engine restarts, one at a time. A loss reported while a pass runs asks for one more
// pass after it: whatever that pass had already recovered lived on the worker that was just lost. Losses reported
// during one pass ask for a single further pass, since it recovers everything still open.
export class RecoveryRuns {
  #running: Promise<void> | null = null
  #again = false
  readonly #pass: (first: boolean) => Promise<void>

  constructor(pass: (first: boolean) => Promise<void>) {
    this.#pass = pass
  }

  // Whether another pass is due after the running one.
  get pending(): boolean {
    return this.#again
  }

  request(): Promise<void> {
    if (this.#running) {
      this.#again = true
      return this.#running
    }
    this.#running = this.#loop()
    return this.#running
  }

  async #loop(): Promise<void> {
    // The run is in place before its first pass starts, so a loss the pass reports at once asks for another pass.
    await Promise.resolve()
    let first = true
    do {
      this.#again = false
      try {
        await this.#pass(first)
      } catch (error) {
        console.log(`[recovery] pass failed: ${String(error)}`)
      }
      first = false
    } while (this.#again)
    // Cleared in the same step that found no pass due, so a loss reported from here on starts a new run instead of
    // asking a run that has already ended for one more pass.
    this.#running = null
  }
}
