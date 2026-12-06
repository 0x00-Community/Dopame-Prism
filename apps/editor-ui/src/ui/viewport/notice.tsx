import { useEffect, useLayoutEffect, useRef, useState, type CSSProperties } from 'react'
import { useApp } from '../../state/store.ts'
import { dismissNotice } from '../../state/notify.ts'

const SHOWN_MS = 3000
const GAP = 8

function besideDialog(toast: HTMLElement): CSSProperties | null {
  const dialogs = document.querySelectorAll<HTMLElement>('.dialog-backdrop .dialog')
  const dialog = dialogs[dialogs.length - 1]
  if (!dialog) return null
  if (dialog.style.visibility === 'hidden') return { visibility: 'hidden' }
  const box = dialog.getBoundingClientRect()
  const title = dialog.querySelector('.dialog-title')?.getBoundingClientRect()
  const below = box.bottom + GAP
  const above = box.top - GAP - toast.offsetHeight
  const top = below + toast.offsetHeight + GAP <= window.innerHeight ? below : above >= GAP ? above : (title?.bottom ?? box.top) + GAP
  return { position: 'fixed', top, left: box.left + box.width / 2 }
}

export function NoticeToast() {
  const notice = useApp((s) => s.notice)
  const dialog = useApp((s) => s.dialog)
  const ref = useRef<HTMLDivElement>(null)
  const [place, setPlace] = useState<CSSProperties | null>(null)
  useEffect(() => {
    if (!notice) return
    const timer = setTimeout(() => dismissNotice(notice.id), SHOWN_MS)
    return () => clearTimeout(timer)
  }, [notice?.id])
  useLayoutEffect(() => {
    const toast = ref.current
    if (!toast) {
      setPlace(null)
      return
    }
    const fit = () => setPlace(besideDialog(toast))
    fit()
    const dialogs = Array.from(document.querySelectorAll<HTMLElement>('.dialog-backdrop .dialog'))
    const resized = typeof ResizeObserver === 'undefined' ? null : new ResizeObserver(fit)
    const moved = typeof MutationObserver === 'undefined' ? null : new MutationObserver(fit)
    for (const d of dialogs) {
      resized?.observe(d)
      moved?.observe(d, { attributes: true, attributeFilter: ['style', 'class'] })
    }
    return () => {
      resized?.disconnect()
      moved?.disconnect()
    }
  }, [notice?.id, dialog])
  if (!notice) return null
  return (
    <div key={notice.id} ref={ref} className={`notice-toast ${notice.kind}`} style={place ?? undefined} role={notice.kind === 'refusal' ? 'alert' : 'status'}>
      {notice.text}
    </div>
  )
}
