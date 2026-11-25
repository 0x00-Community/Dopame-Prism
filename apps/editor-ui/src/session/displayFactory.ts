import type { DisplayFactory } from '../model/display.ts'

let factory: DisplayFactory | null = null

export function setDisplayFactory(next: DisplayFactory): void {
  factory = next
}

export function displayFactory(): DisplayFactory {
  if (!factory) throw new Error('The display is not ready yet.')
  return factory
}
