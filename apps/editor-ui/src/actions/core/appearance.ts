import { applyAppearance, savePrefs, stepTheme, THEMES, type Preferences } from '../../platform/prefs.ts'
import { store } from '../../state/store.ts'
import { viewport } from '../../platform/viewport.ts'

export function setPreferences(patch: Partial<Preferences>): void {
  const next = { ...store.state.prefs, ...patch }
  store.set({ prefs: next })
  savePrefs(next)
  applyAppearance(next)
  viewport.invalidate()
}

export function stepInterfaceTheme(step: -1 | 1): void {
  const theme = stepTheme(store.state.prefs.theme, step)
  if (theme === store.state.prefs.theme) return
  setPreferences({ theme })
  store.set({ status: `Color Theme: ${THEMES.find((t) => t.id === theme)?.label ?? theme}` })
}
