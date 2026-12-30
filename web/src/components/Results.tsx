import { useMemo, useState } from 'react'
import { typeColor } from '../bubbleTypes'
import { formatBp, formatCount, formatPercent, plural } from '../format'
import type { Cut, GraphData } from '../graph'
import type { GraphClient } from '../graphClient'
import { saveFile } from '../saveFile'
import { bubblesOfChain, countDepths, countSizes, countTypes, largest } from '../statistics'
import { BubbleList } from './BubbleList'
import { ChainList } from './ChainList'
import { BarList, SizeChart } from './Charts'

interface ResultsProps {
  graph: GraphData
  client: GraphClient
}

type Download =
  | { state: 'none' }
  | { state: 'cutting'; fraction: number }
  | { state: 'done'; fileName: string; cut: Cut }
  | { state: 'failed'; error: string }

const VIZ_URL = 'https://fawaz-dabbaghieh.github.io/gfaidx-viz/'

export function Results({ graph, client }: ResultsProps) {
  const total = graph.bubbles.type.length
  // One entry per bubble, replaced as a whole when it changes.
  const [selected, setSelected] = useState(() => new Uint8Array(total))
  const [download, setDownload] = useState<Download>({ state: 'none' })
  const selectedCount = useMemo(() => selected.reduce((sum, value) => sum + value, 0), [selected])

  const types = useMemo(
    () =>
      countTypes(graph).map(({ type, count, withCycle, withInversion }) => ({
        name: type.name,
        description:
          type.key === 'complex'
            ? `${type.description} ${traitCounts(withCycle, withInversion)}`
            : type.description,
        count,
        color: typeColor(type),
      })),
    [graph],
  )
  const sizes = useMemo(() => countSizes(graph), [graph])
  const depths = useMemo(() => countDepths(graph), [graph])
  const deepest = depths.length === 1 ? 0 : largest(graph.bubbles.depth)
  const baseName = graph.fileName.replace(/(\.gfa)?(\.b?gz)?$/i, '')

  const select = (bubbles: Iterable<number>, isSelected: boolean) =>
    setSelected(current => {
      const next = current.slice()
      for (const bubble of bubbles) next[bubble] = isSelected ? 1 : 0
      return next
    })

  const saveBubbles = async (bubbles: Uint32Array<ArrayBuffer>) => {
    setDownload({ state: 'cutting', fraction: 0 })
    try {
      const cut = await client.cut(bubbles, ({ fraction }) => setDownload({ state: 'cutting', fraction: fraction ?? 0 }))
      const name = bubbles.length === 1 ? `bubble_${bubbles[0] + 1}` : `${bubbles.length}_bubbles`
      const fileName = `${baseName}.${name}.gfa`
      saveFile(cut.gfa, fileName)
      setDownload({ state: 'done', fileName, cut })
    } catch (error) {
      setDownload({ state: 'failed', error: error instanceof Error ? error.message : String(error) })
    }
  }
  const saveSelected = () => {
    const bubbles: number[] = []
    selected.forEach((value, i) => value && bubbles.push(i))
    saveBubbles(Uint32Array.from(bubbles))
  }

  return (
    <main>
      <section className="card">
        <h2>{graph.fileName}</h2>
        <p className="hint">
          {plural(graph.nodes, 'node')} · {plural(graph.links, 'link')} · {formatBp(graph.bp)} of sequence ·{' '}
          {graph.pathNames.length === 0
            ? 'no paths'
            : `${plural(graph.haplotypes, 'haplotype')} in ${plural(graph.pathNames.length, 'path')}`}{' '}
          · read in {graph.seconds.toFixed(1)} s with {formatCount(Math.round(graph.memoryBytes / 2 ** 20))} MB of memory
        </p>
        {total === 0 ? (
          <p>BubbleGun2 found no bubbles in this graph.</p>
        ) : (
          <dl className="tiles">
            <Tile label="Bubbles" value={formatCount(total)} />
            <Tile label="Sequence in bubble chains" value={formatPercent(graph.bpInBubblesPct)} />
            <Tile label="Deepest nesting" value={deepest === 0 ? 'none' : plural(deepest, 'level')} />
            <Tile label="Longest chain" value={formatBp(largest(graph.chains.bp))} />
          </dl>
        )}
      </section>

      {total > 0 && (
        <>
          <div className="charts">
            <section className="card">
              <h3>Types</h3>
              <BarList bars={types} />
            </section>
            <section className="card">
              <h3>Sizes</h3>
              <SizeChart sizes={sizes} />
            </section>
            <section className="card">
              <h3>Nesting</h3>
              <BarList bars={depths} isCompact />
              <p className="hint">Level 1 bubbles lie inside one other bubble, level 2 inside two, and so on.</p>
            </section>
          </div>
          <section className="card">
            <h3>Longest chains</h3>
            <p className="hint">A chain is a row of bubbles where each one starts at the node the last one ended at.</p>
            <ChainList graph={graph} onSelect={chain => select(bubblesOfChain(graph, chain), true)} />
          </section>
          <BubbleList
            graph={graph}
            client={client}
            baseName={baseName}
            selected={selected}
            onSelect={select}
            onSave={bubble => saveBubbles(Uint32Array.of(bubble))}
            isSaving={download.state === 'cutting'}
          />
        </>
      )}

      {(selectedCount > 0 || download.state !== 'none') && (
        <div className="selection-bar" role="status">
          {selectedCount > 0 && (
            <>
              <strong>{plural(selectedCount, 'bubble')} selected</strong>
              <button
                type="button"
                className="button primary"
                disabled={download.state === 'cutting'}
                onClick={saveSelected}
              >
                Download as GFA
              </button>
              <button type="button" className="button" onClick={() => setSelected(new Uint8Array(total))}>
                Clear selection
              </button>
            </>
          )}
          {download.state === 'cutting' && (
            <>
              <progress value={download.fraction} aria-label="Cutting out the bubbles" />
              Reading the paths…
            </>
          )}
          {download.state === 'failed' && <span className="error">{download.error}</span>}
          {download.state === 'done' && (
            <span>
              Saved {download.fileName}: {plural(download.cut.nodes, 'node')}, {plural(download.cut.links, 'link')},{' '}
              {plural(download.cut.paths, 'path piece')}. Open it in{' '}
              <a href={VIZ_URL} target="_blank" rel="noopener noreferrer">
                gfaidx-viz
              </a>{' '}
              to see it.
            </span>
          )}
        </div>
      )}
    </main>
  )
}

function traitCounts(withCycle: number, withInversion: number): string {
  const counts = [
    withCycle > 0 && `${formatCount(withCycle)} with a cycle`,
    withInversion > 0 && `${formatCount(withInversion)} with an inversion`,
  ]
  return `Here: ${counts.filter(Boolean).join(', ')}.`
}

function Tile({ label, value }: { label: string; value: string }) {
  return (
    <div>
      <dt>{label}</dt>
      <dd>{value}</dd>
    </div>
  )
}
