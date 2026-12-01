export type FieldKeyAction = 'apply' | 'submit' | 'revert' | 'cancel' | null

export function fieldKeyAction(key: string, draft: string | null, parsed: number | null, current: number): FieldKeyAction {
  if (key === 'Escape') return 'cancel'
  if (key !== 'Enter') return null
  if (draft === null) return 'submit'
  if (parsed === null) return 'revert'
  return parsed === current ? 'submit' : 'apply'
}
