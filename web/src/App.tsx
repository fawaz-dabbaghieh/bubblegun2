import { useEffect, useRef, useState } from 'react'
import { Header } from './components/Header'
import { Results } from './components/Results'
import { StartPage } from './components/StartPage'
import type { GraphData, Progress } from './graph'
import { GraphClient } from './graphClient'

type View =
  | { kind: 'start'; error: string | null }
  | { kind: 'loading'; fileName: string; progress: Progress }
  | { kind: 'graph'; graph: GraphData; client: GraphClient }

export function App() {
  const [view, setView] = useState<View>({ kind: 'start', error: null })
  const [isDragging, setIsDragging] = useState(false)
  const client = useRef<GraphClient | null>(null)

  const close = () => {
    client.current?.close()
    client.current = null
    setView({ kind: 'start', error: null })
  }

  const open = async (file: File) => {
    client.current?.close()
    const opened = new GraphClient()
    client.current = opened
    const show = (next: View) => {
      // Another file may have been opened, or this one closed, since.
      if (client.current === opened) setView(next)
    }
    show({ kind: 'loading', fileName: file.name, progress: { step: 'reading', fraction: 0 } })
    try {
      const graph = await opened.open(file, progress => show({ kind: 'loading', fileName: file.name, progress }))
      show({ kind: 'graph', graph, client: opened })
    } catch (error) {
      show({ kind: 'start', error: `${file.name}: ${error instanceof Error ? error.message : error}` })
      opened.close()
    }
  }

  // A graph can be dropped anywhere on the page.
  const openDropped = useRef(open)
  useEffect(() => {
    openDropped.current = open
  })
  useEffect(() => {
    let depth = 0
    const hasFile = (event: DragEvent) => event.dataTransfer?.types.includes('Files') ?? false
    const onEnter = (event: DragEvent) => {
      if (!hasFile(event)) return
      depth++
      setIsDragging(true)
    }
    const onLeave = (event: DragEvent) => {
      if (hasFile(event) && --depth === 0) setIsDragging(false)
    }
    const onOver = (event: DragEvent) => event.preventDefault()
    const onDrop = (event: DragEvent) => {
      event.preventDefault()
      depth = 0
      setIsDragging(false)
      const file = event.dataTransfer?.files[0]
      if (file) openDropped.current(file)
    }
    window.addEventListener('dragenter', onEnter)
    window.addEventListener('dragleave', onLeave)
    window.addEventListener('dragover', onOver)
    window.addEventListener('drop', onDrop)
    return () => {
      window.removeEventListener('dragenter', onEnter)
      window.removeEventListener('dragleave', onLeave)
      window.removeEventListener('dragover', onOver)
      window.removeEventListener('drop', onDrop)
    }
  }, [])

  return (
    <>
      <Header onHome={view.kind === 'start' ? null : close} />
      {view.kind === 'start' && <StartPage error={view.error} onOpen={open} />}
      {view.kind === 'loading' && <Loading fileName={view.fileName} progress={view.progress} onCancel={close} />}
      {view.kind === 'graph' && <Results key={view.graph.fileName} graph={view.graph} client={view.client} />}
      {isDragging && <div className="drop-overlay">Drop the GFA file to open it</div>}
    </>
  )
}

function Loading({ fileName, progress, onCancel }: { fileName: string; progress: Progress; onCancel: () => void }) {
  const text = progress.step === 'reading' ? 'Reading the graph' : 'Finding bubbles'
  return (
    <main className="start-page">
      <div className="card" aria-live="polite">
        <h2>{fileName}</h2>
        <p>
          {text}
          {progress.fraction !== null && ` (${Math.floor(progress.fraction * 100)}%)`}…
        </p>
        <progress value={progress.fraction ?? undefined} aria-label={text} />
        <p>
          <button type="button" className="button" onClick={onCancel}>
            Cancel
          </button>
        </p>
      </div>
    </main>
  )
}
