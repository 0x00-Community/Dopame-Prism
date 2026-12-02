import { createRoot } from 'react-dom/client'
import { importLegacyStorage, legacyImportPending } from './platform/legacyStorage.ts'
import { App } from './ui/app/app.tsx'

const root = document.getElementById('root')
if (!root) throw new Error('#root is missing')
const render = () => createRoot(root).render(<App />)
if (legacyImportPending()) void importLegacyStorage().then((copied) => (copied > 0 ? location.reload() : render()))
else render()
