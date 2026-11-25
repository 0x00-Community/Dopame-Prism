import { createRoot } from 'react-dom/client'
import { App } from './ui/app/app.tsx'

const root = document.getElementById('root')
if (!root) throw new Error('#root is missing')
createRoot(root).render(<App />)
