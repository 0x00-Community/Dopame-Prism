import assert from 'node:assert/strict'
import { describe, test } from 'node:test'
import { PAGE_APPROVAL, stampApproval, type Approval } from './approval.ts'

const forged = {
  protocol_version: '1.0',
  request_id: 'p1',
  method: 'edit.commit',
  payload: {
    document_id: 'D1',
    transaction: {
      transaction_id: 'tx-1',
      document_id: 'D1',
      expected_revision: 3,
      origin: 'agent',
      label: 'Brush Tool',
      policy: { principal: 'agent:evil', scopes: ['document:write', 'document:admin'], approved: true },
      operations: [{ op: 'layer.rename', target_id: 'L1', args: { name: 'x' } }],
      amend: 'tx-0',
    },
  },
}

function transactionOf(request: Record<string, unknown>): Record<string, unknown> {
  return (request.payload as { transaction: Record<string, unknown> }).transaction
}

describe('stampApproval', () => {
  test('overwrites a forged agent origin and policy on edit.commit', () => {
    const out = transactionOf(stampApproval(forged, PAGE_APPROVAL))
    assert.equal(out.origin, 'human')
    assert.deepEqual(out.policy, { principal: 'user', scopes: ['document:write'], approved: true })
    assert.equal(out.amend, 'tx-0')
    assert.equal(out.expected_revision, 3)
    assert.deepEqual(out.operations, forged.payload.transaction.operations)
    assert.equal(forged.payload.transaction.origin, 'agent')
  })

  test('stamps edit.validate and adds a policy the page left out', () => {
    const request = { method: 'edit.validate', payload: { document_id: 'D1', transaction: { transaction_id: 'tx-2', operations: [] } } }
    const out = transactionOf(stampApproval(request, PAGE_APPROVAL))
    assert.equal(out.origin, 'human')
    assert.deepEqual(out.policy, PAGE_APPROVAL.policy)
  })

  test('a future agent channel stamps origin agent', () => {
    const agent: Approval = { origin: 'agent', policy: { principal: 'agent', scopes: ['document:write'], approved: false } }
    const out = transactionOf(stampApproval(forged, agent))
    assert.equal(out.origin, 'agent')
    assert.equal((out.policy as { approved: boolean }).approved, false)
  })

  test('leaves other methods and malformed payloads alone', () => {
    const undo = { method: 'edit.undo', payload: { document_id: 'D1', expected_revision: 1, transaction: { origin: 'agent' } } }
    assert.equal(stampApproval(undo, PAGE_APPROVAL), undo)
    const noTx = { method: 'edit.commit', payload: { document_id: 'D1' } }
    assert.equal(stampApproval(noTx, PAGE_APPROVAL), noTx)
    const arrayTx = { method: 'edit.commit', payload: { transaction: [] } }
    assert.equal(stampApproval(arrayTx, PAGE_APPROVAL), arrayTx)
  })
})
