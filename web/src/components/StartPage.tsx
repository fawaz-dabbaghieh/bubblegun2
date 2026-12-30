import { useRef } from 'react'
import { exampleGfa } from '../exampleGraph'

interface StartPageProps {
  error: string | null
  onOpen: (file: File) => void
}

export function StartPage({ error, onOpen }: StartPageProps) {
  const input = useRef<HTMLInputElement>(null)
  return (
    <main className="start-page">
      <div className="card">
        <h2>Find the bubbles in a genome graph</h2>
        <p>
          A bubble is a place where the genomes in a graph differ: the paths split at one node and meet again at
          another. See how many there are, how large and how nested, and download any of them as a small graph.
        </p>
        {error && (
          <p className="error" role="alert">
            {error}
          </p>
        )}
        <p className="start-actions">
          <button type="button" className="button primary" onClick={() => input.current?.click()}>
            Open GFA file
          </button>
          <span className="hint">or drop one on the page (.gfa or .gfa.gz)</span>
          <input
            ref={input}
            type="file"
            aria-label="GFA file"
            hidden
            onChange={event => {
              const file = event.currentTarget.files?.[0]
              if (file) onOpen(file)
            }}
          />
        </p>
        <p className="privacy">
          <strong>Your graph stays on your computer.</strong> BubbleGun2 runs inside this page, and nothing is uploaded.
        </p>
        <div className="start-example">
          <h3>No graph at hand?</h3>
          <button
            type="button"
            className="link"
            onClick={() => onOpen(new File([exampleGfa()], 'example.gfa'))}
          >
            Try the example
          </button>
          <p className="hint">A made-up region in 8 haplotypes, with an inversion and a stretch that one of them has twice.</p>
        </div>
      </div>
    </main>
  )
}
