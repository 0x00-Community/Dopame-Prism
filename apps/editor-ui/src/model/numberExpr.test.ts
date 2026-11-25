import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { evaluateNumber, formatNumber, joinUnit, stepDecimals } from './numberExpr.ts'

describe('evaluateNumber', () => {
  test('numbers and arithmetic with precedence and parentheses', () => {
    assert.equal(evaluateNumber('42'), 42)
    assert.equal(evaluateNumber('.5'), 0.5)
    assert.equal(evaluateNumber('2+3*4'), 14)
    assert.equal(evaluateNumber('(2 + 3) * 4'), 20)
    assert.equal(evaluateNumber('10 - 4 - 3'), 3)
    assert.equal(evaluateNumber('100 / 4 / 5'), 5)
    assert.equal(evaluateNumber('-3 * -2'), 6)
    assert.equal(evaluateNumber('+7'), 7)
  })

  test('a trailing unit is ignored and a comma is a decimal point', () => {
    assert.equal(evaluateNumber('12 px'), 12)
    assert.equal(evaluateNumber('50%'), 50)
    assert.equal(evaluateNumber('45°'), 45)
    assert.equal(evaluateNumber('1,5'), 1.5)
    assert.equal(evaluateNumber('2*3 px'), 6)
  })

  test('malformed or non-finite input is null', () => {
    for (const bad of ['', '   ', 'abc', '2*', '(1+2', '1+2)', '1/0', '3 4', '1..2', 'px']) assert.equal(evaluateNumber(bad), null, bad)
  })
})

describe('number formatting', () => {
  test('stepDecimals and formatNumber follow the step', () => {
    assert.equal(stepDecimals(1), 0)
    assert.equal(stepDecimals(0.1), 1)
    assert.equal(stepDecimals(0.01), 2)
    assert.equal(formatNumber(1.26, 0.1), '1.3')
    assert.equal(formatNumber(7, 1), '7')
  })

  test('joinUnit spaces word units and glues symbols', () => {
    assert.equal(joinUnit('5', 'px'), '5 px')
    assert.equal(joinUnit('5', '%'), '5%')
    assert.equal(joinUnit('5', '°'), '5°')
    assert.equal(joinUnit('5', undefined), '5')
  })
})
