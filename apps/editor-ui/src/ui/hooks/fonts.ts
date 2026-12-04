import { useEffect, useSyncExternalStore } from 'react'
import { fontList, loadFonts, subscribeFonts, type FontList } from '../../paint/fonts.ts'

export function useFontList(): FontList {
  const list = useSyncExternalStore(subscribeFonts, fontList)
  useEffect(() => {
    void loadFonts()
  }, [])
  return list
}
