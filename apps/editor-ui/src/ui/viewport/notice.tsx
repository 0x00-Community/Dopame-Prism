import { useEffect } from 'react'
import { useApp } from '../../state/store.ts'
import { dismissNotice } from '../../state/notify.ts'

const SHOWN_MS = 3000

export function NoticeToast() {
  const notice = useApp((s) => s.notice)
  useEffect(() => {
    if (!notice) return
    const timer = setTimeout(() => dismissNotice(notice.id), SHOWN_MS)
    return () => clearTimeout(timer)
  }, [notice?.id])
  if (!notice) return null
  return (
    <div key={notice.id} className={`notice-toast ${notice.kind}`} role={notice.kind === 'refusal' ? 'alert' : 'status'}>
      {notice.text}
    </div>
  )
}
