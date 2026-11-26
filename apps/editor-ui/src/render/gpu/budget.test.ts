import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { type BudgetAccount, budgetBytes, FALLBACK_BUDGET, GpuMemory, MAX_BUDGET, MiB, MIN_BUDGET, shareBudget, waterFill } from './budget.ts'

const GiB = 1024 * MiB

describe('budgetBytes', () => {
  test('a quarter of RAM by default, clamped to [512 MiB, 8 GiB]', () => {
    assert.equal(budgetBytes(16 * GiB, 25), 4 * GiB)
    assert.equal(budgetBytes(1 * GiB, 25), MIN_BUDGET)
    assert.equal(budgetBytes(128 * GiB, 25), MAX_BUDGET)
    assert.equal(budgetBytes(16 * GiB, 50), 8 * GiB)
  })

  test('unknown RAM falls back to 2 GiB and an override in MiB wins', () => {
    assert.equal(budgetBytes(0, 25), FALLBACK_BUDGET)
    assert.equal(budgetBytes(Number.NaN, 25), FALLBACK_BUDGET)
    assert.equal(budgetBytes(16 * GiB, 25, 300), 300 * MiB)
    assert.equal(budgetBytes(16 * GiB, 25, 1), 16 * MiB)
    assert.equal(budgetBytes(16 * GiB, 25, 0), 4 * GiB)
  })
})

describe('waterFill', () => {
  test('small demands are met in full and the rest is split evenly', () => {
    const items = [
      { floor: 0, want: 10 },
      { floor: 0, want: 100 },
      { floor: 0, want: 100 },
    ]
    assert.deepEqual(waterFill(110, items), [10, 50, 50])
    assert.deepEqual(waterFill(1000, items), [10, 100, 100])
  })

  test('floors are kept even when they exceed the capacity', () => {
    assert.deepEqual(waterFill(10, [{ floor: 8, want: 20 }, { floor: 6, want: 6 }]), [8, 6])
    assert.deepEqual(waterFill(20, [{ floor: 8, want: 20 }, { floor: 6, want: 6 }]), [14, 6])
  })

  test('never gives more than the demand or the capacity', () => {
    const items = Array.from({ length: 7 }, (_, i) => ({ floor: i, want: 3 * i + 5 }))
    for (const capacity of [0, 13, 50, 97, 200]) {
      const got = waterFill(capacity, items)
      got.forEach((g, i) => assert.ok(g >= items[i]!.floor && g <= Math.max(items[i]!.floor, items[i]!.want)))
      const floors = items.reduce((n, c) => n + c.floor, 0)
      assert.ok(got.reduce((n, g) => n + g, 0) <= Math.max(capacity, floors))
    }
  })
})

describe('shareBudget', () => {
  test('the active claim is served first, the background shares what is left', () => {
    const got = shareBudget(1000, [
      { held: 600, floor: 0, want: 600, active: false },
      { held: 300, floor: 0, want: 700, active: true },
      { held: 200, floor: 0, want: 200, active: false },
    ])
    assert.deepEqual(got, [150, 700, 150])
  })

  test('background floors are reserved before the active claim', () => {
    const got = shareBudget(1000, [
      { held: 500, floor: 400, want: 500, active: false },
      { held: 0, floor: 0, want: 2000, active: true },
    ])
    assert.deepEqual(got, [400, 600])
  })

  test('everything fits: every claim gets its want', () => {
    const claims = [
      { held: 100, floor: 0, want: 100, active: false },
      { held: 200, floor: 50, want: 300, active: true },
    ]
    assert.deepEqual(shareBudget(1000, claims), [100, 300])
  })

  test('the active floor holds even when it is over the total', () => {
    assert.deepEqual(shareBudget(100, [{ held: 300, floor: 250, want: 300, active: true }]), [250])
  })
})

class FakeDoc implements BudgetAccount {
  held_: number
  fixed: number
  backgrounded = 0
  constructor(
    readonly label: string,
    held: number,
    fixed = 0,
  ) {
    this.held_ = held
    this.fixed = fixed
  }
  held(): number {
    return this.held_
  }
  floor(): number {
    return this.fixed
  }
  shrink(bytes: number): void {
    this.held_ = Math.max(this.fixed, Math.min(this.held_, bytes))
  }
  background(): void {
    this.backgrounded++
  }
}

describe('GpuMemory', () => {
  test('growth inside the total is granted without touching anyone', () => {
    const m = new GpuMemory(1000)
    const a = new FakeDoc('a', 300)
    const b = new FakeDoc('b', 300)
    m.register(a)
    m.register(b)
    m.activate(a)
    assert.equal(m.request(a, 400), true)
    assert.equal(b.held_, 300)
    assert.equal(m.shrinks, 0)
  })

  test('the active document squeezes the background ones evenly, with 1/16 of the total as slack', () => {
    const m = new GpuMemory(1000)
    const a = new FakeDoc('a', 100)
    const b = new FakeDoc('b', 500)
    const c = new FakeDoc('c', 300)
    for (const d of [a, b, c]) m.register(d)
    m.activate(a)
    assert.equal(m.request(a, 400), true)
    assert.equal(a.held_ + 400 + b.held_ + c.held_ <= 1000, true)
    assert.equal(b.held_, 219)
    assert.equal(c.held_, 219)
  })

  test('pinned bytes in the background are never squeezed', () => {
    const m = new GpuMemory(1000)
    const a = new FakeDoc('a', 0)
    const b = new FakeDoc('b', 900, 800)
    m.register(a)
    m.register(b)
    m.activate(a)
    assert.equal(m.request(a, 500), false)
    assert.equal(b.held_, 800)
  })

  test('activation backgrounds the previous document; a lower total shrinks everyone', () => {
    const m = new GpuMemory(1000)
    const a = new FakeDoc('a', 400)
    const b = new FakeDoc('b', 400)
    m.register(a)
    m.register(b)
    m.activate(a)
    m.activate(b)
    assert.equal(a.backgrounded, 1)
    assert.equal(b.backgrounded, 0)
    m.total = 500
    assert.equal(b.held_, 400)
    assert.equal(a.held_, 100)
    m.total = 200
    assert.equal(b.held_, 200)
    assert.equal(a.held_, 0)
    m.unregister(b)
    assert.equal(m.report().accounts.length, 1)
    assert.equal(m.isActive(b), false)
  })

  test('a background document asking for room gets only its fair share', () => {
    const m = new GpuMemory(1000)
    const a = new FakeDoc('a', 600)
    const b = new FakeDoc('b', 100)
    const c = new FakeDoc('c', 300)
    for (const d of [a, b, c]) m.register(d)
    m.activate(a)
    assert.equal(m.request(b, 300), false)
    assert.equal(a.held_, 600)
    assert.equal(c.held_, 200)
  })
})
