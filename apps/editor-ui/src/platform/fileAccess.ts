export interface FileType {
  readonly description: string
  readonly accept: Readonly<Record<string, readonly string[]>>
}

export const IMAGE_FILES: FileType = { description: 'Images', accept: { 'image/*': ['.psd', '.png', '.jpg', '.jpeg', '.gif', '.bmp', '.tif', '.tiff'] } }

type OpenPicker = (o: { types?: readonly FileType[]; multiple?: boolean }) => Promise<FileSystemFileHandle[]>
type SavePicker = (o: { suggestedName: string; types: readonly FileType[] }) => Promise<FileSystemFileHandle>
type FolderPicker = (o: { mode: 'read' | 'readwrite' }) => Promise<FileSystemDirectoryHandle>

function api<K extends 'showOpenFilePicker' | 'showSaveFilePicker' | 'showDirectoryPicker'>(name: K): NonNullable<Pickers[K]> {
  const picker = (window as unknown as Pickers)[name]
  if (!picker) throw new Error(`${name} is not available`)
  return picker as NonNullable<Pickers[K]>
}

interface Pickers {
  readonly showOpenFilePicker?: OpenPicker
  readonly showSaveFilePicker?: SavePicker
  readonly showDirectoryPicker?: FolderPicker
}

async function unlessAborted<T>(run: () => Promise<T>): Promise<T | null> {
  try {
    return await run()
  } catch (error) {
    if ((error as DOMException).name === 'AbortError') return null
    throw error
  }
}

export function pickFiles(o: { readonly types?: readonly FileType[]; readonly multiple?: boolean } = {}): Promise<File[] | null> {
  const picker = api('showOpenFilePicker')
  return unlessAborted(async () => {
    const handles = await picker({ ...(o.types ? { types: o.types } : {}), multiple: o.multiple ?? false })
    return Promise.all(handles.map((h) => h.getFile()))
  })
}

export async function pickFile(types: readonly FileType[]): Promise<File | null> {
  const files = await pickFiles({ types, multiple: false })
  return files?.[0] ?? null
}

export function pickImages(): Promise<File[] | null> {
  return pickFiles({ types: [IMAGE_FILES], multiple: true })
}

export function pickSaveHandle(suggestedName: string, types: readonly FileType[]): Promise<FileSystemFileHandle | null> {
  const picker = api('showSaveFilePicker')
  return unlessAborted(() => picker({ suggestedName, types }))
}

export function pickFolder(mode: 'read' | 'readwrite' = 'readwrite'): Promise<FileSystemDirectoryHandle | null> {
  const picker = api('showDirectoryPicker')
  return unlessAborted(() => picker({ mode }))
}

export async function writeFile(handle: FileSystemFileHandle, write: (stream: FileSystemWritableFileStream) => Promise<void>): Promise<void> {
  const stream = await handle.createWritable()
  try {
    await write(stream)
  } catch (error) {
    await stream.abort().catch(() => undefined)
    throw error
  }
  await stream.close()
}

export function writeBytes(handle: FileSystemFileHandle, data: string | Blob | Uint8Array): Promise<void> {
  return writeFile(handle, (stream) => stream.write(data as string | Blob | Uint8Array<ArrayBuffer>))
}

export function fileIn(dir: FileSystemDirectoryHandle, name: string): Promise<FileSystemFileHandle> {
  return dir.getFileHandle(name, { create: true })
}
