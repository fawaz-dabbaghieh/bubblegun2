import { useDeferredValue, useMemo, useState } from 'react'
import { bubbleType, typeColor } from '../bubbleTypes'
import { formatBp, formatCount, plural } from '../format'
import { endNames, type GraphData, referenceName, splitPathName } from '../graph'
import type { GraphClient } from '../graphClient'
import { type Filter, NO_FILTER, parseRegion, selectRows, type Sort, type SortKey, tableToTsv } from '../rows'
import { saveFile } from '../saveFile'
import { countTypes } from '../statistics'
import { useVisibleRows } from './useVisibleRows'

const ROW_HEIGHT = 30

interface BubbleListProps {
  graph: GraphData
  client: GraphClient
  baseName: string
  selected: Uint8Array
  onSelect: (bubbles: Iterable<number>, isSelected: boolean) => void
  onSave: (bubble: number) => void
  isSaving: boolean
}

// A number typed by hand, or null for none.
function parseNumber(text: string): number | null {
  const digits = text.replace(/[,\s]/g, '')
  return digits === '' || Number.isNaN(Number(digits)) ? null : Number(digits)
}

export function BubbleList({ graph, client, baseName, selected, onSelect, onSave, isSaving }: BubbleListProps) {
  const { bubbles } = graph
  const types = useMemo(() => countTypes(graph), [graph])
  const reference = useMemo(() => referenceName(graph), [graph])
  const [filter, setFilter] = useState<Filter>(NO_FILTER)
  const [minText, setMinText] = useState('')
  const [maxText, setMaxText] = useState('')
  const [search, setSearch] = useState('')
  const [searchError, setSearchError] = useState<string | null>(null)
  const [sort, setSort] = useState<Sort>({ key: 'bp', descending: true })
  const [marked, setMarked] = useState<number | null>(null)

  // Typing stays quick while a long table is put in order.
  const shownFilter = useDeferredValue(filter)
  const rows = useMemo(() => selectRows(graph, shownFilter, sort), [graph, shownFilter, sort])
  const { listRef, onScroll, first, last, above, below, scrollToRow } = useVisibleRows(rows, ROW_HEIGHT)
  const allSelected = useMemo(() => rows.length > 0 && rows.every(i => selected[i]), [rows, selected])

  const change = (part: Partial<Filter>) => setFilter(current => ({ ...current, ...part }))
  const clear = () => {
    setFilter(NO_FILTER)
    setMinText('')
    setMaxText('')
    setSearch('')
    setSearchError(null)
  }

  const find = async () => {
    setSearchError(null)
    const text = search.trim()
    if (!text) {
      change({ region: null, withNode: null })
      return
    }
    const region = parseRegion(text, graph)
    if (region) {
      change({ region, withNode: null })
      return
    }
    const withNode = await client.bubblesWithNode(text)
    if (withNode.length > 0) change({ region: null, withNode })
    else setSearchError(`No bubble holds a node “${text}”${reference ? ', and it is not a region of the reference' : ''}.`)
  }

  const goTo = (bubble: number) => {
    setMarked(bubble)
    const row = rows.indexOf(bubble)
    if (row >= 0) {
      scrollToRow(row, false)
    } else {
      clear()
      scrollToRow(selectRows(graph, NO_FILTER, sort).indexOf(bubble), true)
    }
  }

  const columns: { key: SortKey | null; label: string; width: number; numeric?: boolean }[] = [
    { key: 'id', label: 'ID', width: 90, numeric: true },
    { key: null, label: 'Type', width: 205 },
    ...(reference ? [{ key: 'position', label: `Position on ${reference}`, width: 180 } as const] : []),
    { key: null, label: 'From – to node', width: 190 },
    { key: 'nodes', label: 'Nodes inside', width: 120, numeric: true },
    { key: 'bp', label: 'Sequence inside', width: 145, numeric: true },
    { key: 'depth', label: 'Level', width: 70, numeric: true },
    { key: null, label: 'Lies in', width: 90, numeric: true },
    { key: null, label: 'Chain', width: 80, numeric: true },
    { key: null, label: '', width: 90 },
  ]
  const sortBy = (key: SortKey) =>
    setSort(current => ({
      key,
      // Largest first, but IDs and positions from the start.
      descending: current.key === key ? !current.descending : key !== 'id' && key !== 'position',
    }))

  return (
    <section className="card">
      <h3>All bubbles</h3>
      <form
        className="filters"
        onSubmit={event => {
          event.preventDefault()
          find()
        }}
      >
        <label>
          Type
          <select
            value={filter.type ?? ''}
            onChange={event => {
              const { value } = event.currentTarget
              change({ type: value === '' ? null : Number(value) })
            }}
          >
            <option value="">All types</option>
            {types.map(({ index, type }) => (
              <option key={index} value={index}>
                {type.name}
              </option>
            ))}
          </select>
        </label>
        <label>
          Nesting
          <select
            value={filter.level}
            onChange={event => change({ level: event.currentTarget.value as Filter['level'] })}
          >
            <option value="all">All levels</option>
            <option value="outermost">Outermost only</option>
            <option value="nested">Nested only</option>
          </select>
        </label>
        <label>
          Sequence inside (bp)
          <span>
            <input
              inputMode="numeric"
              placeholder="from"
              aria-label="Sequence inside, from (bp)"
              value={minText}
              onChange={event => {
                setMinText(event.currentTarget.value)
                change({ minBp: parseNumber(event.currentTarget.value) })
              }}
            />
            <input
              inputMode="numeric"
              placeholder="to"
              aria-label="Sequence inside, to (bp)"
              value={maxText}
              onChange={event => {
                setMaxText(event.currentTarget.value)
                change({ maxBp: parseNumber(event.currentTarget.value) })
              }}
            />
          </span>
        </label>
        <label>
          {reference ? 'Region or node' : 'Node'}
          <span>
            <input
              className="search"
              placeholder={reference ? `${exampleRegion(graph)} or a node` : 'Node name'}
              value={search}
              onChange={event => setSearch(event.currentTarget.value)}
            />
            <button type="submit" className="button">
              Find
            </button>
          </span>
        </label>
        <button type="button" className="link" onClick={clear}>
          Clear filters
        </button>
      </form>
      {searchError && <p className="error">{searchError}</p>}

      <div className="table-toolbar">
        <span>
          {rows.length === bubbles.type.length
            ? plural(rows.length, 'bubble')
            : `${formatCount(rows.length)} of ${plural(bubbles.type.length, 'bubble')}`}
        </span>
        <button
          type="button"
          className="link"
          disabled={rows.length === 0}
          onClick={() => saveFile(tableToTsv(graph, rows), `${baseName}.bubbles.tsv`)}
        >
          Download this table (TSV)
        </button>
      </div>

      <div className="bubble-table" ref={listRef} onScroll={onScroll}>
        <table aria-rowcount={rows.length + 1}>
          <colgroup>
            <col style={{ width: 36 }} />
            {columns.map(({ label, width }) => (
              <col key={label} style={{ width }} />
            ))}
          </colgroup>
          <thead>
            <tr>
              <th>
                <input
                  type="checkbox"
                  aria-label="Select all bubbles in the table"
                  checked={allSelected}
                  onChange={() => onSelect(rows, !allSelected)}
                />
              </th>
              {columns.map(({ key, label, numeric }) => (
                <th
                  key={label}
                  className={numeric ? 'numeric' : undefined}
                  aria-sort={sort.key === key ? (sort.descending ? 'descending' : 'ascending') : undefined}
                >
                  {key ? (
                    <button type="button" onClick={() => sortBy(key)}>
                      {label}
                      {sort.key === key && (sort.descending ? ' ↓' : ' ↑')}
                    </button>
                  ) : (
                    label
                  )}
                </th>
              ))}
            </tr>
          </thead>
          <tbody>
            <tr aria-hidden="true" style={{ height: above }} />
            {Array.from(rows.subarray(first, last), (i, k) => {
              const type = bubbleType(bubbles.type[i])
              const ends = endNames(graph, bubbles.source[i], bubbles.sink[i])
              const traits = [bubbles.hasCycle[i] && 'cycle', bubbles.hasInversion[i] && 'inversion']
                .filter(Boolean)
                .join(', ')
              const parent = bubbles.parent[i]
              return (
                <tr
                  key={i}
                  aria-rowindex={first + k + 2}
                  className={marked === i ? 'marked' : undefined}
                  style={{ height: ROW_HEIGHT }}
                >
                  <td>
                    <input
                      type="checkbox"
                      aria-label={`Select bubble ${i + 1}`}
                      checked={selected[i] === 1}
                      onChange={event => onSelect([i], event.currentTarget.checked)}
                    />
                  </td>
                  <td className="numeric">{formatCount(i + 1)}</td>
                  <td>
                    <span className="swatch" style={{ background: typeColor(type) }} />
                    {type.name.replace(' bubble', '')}
                    {traits && <span className="hint"> ({traits})</span>}
                  </td>
                  {reference && <td>{positionOf(graph, i)}</td>}
                  <td title={ends}>{ends}</td>
                  <td className="numeric">{formatCount(bubbles.insideNodes[i])}</td>
                  <td className="numeric">{formatBp(bubbles.insideBp[i])}</td>
                  <td className="numeric">{bubbles.depth[i]}</td>
                  <td className="numeric">
                    {parent < 0 ? (
                      '–'
                    ) : (
                      <button type="button" className="link" title="Go to this bubble" onClick={() => goTo(parent)}>
                        {formatCount(parent + 1)}
                      </button>
                    )}
                  </td>
                  <td className="numeric">{bubbles.chain[i] ? formatCount(bubbles.chain[i]) : '–'}</td>
                  <td>
                    <button
                      type="button"
                      className="link"
                      disabled={isSaving}
                      aria-label={`Download bubble ${i + 1} as GFA`}
                      onClick={() => onSave(i)}
                    >
                      Download
                    </button>
                  </td>
                </tr>
              )
            })}
            <tr aria-hidden="true" style={{ height: below }} />
          </tbody>
        </table>
        {rows.length === 0 && <p className="hint">No bubble fits these filters.</p>}
      </div>
    </section>
  )
}

// Counted from 1, as genome browsers do.
function positionOf(graph: GraphData, bubble: number): string {
  const { refPath, refStart } = graph.bubbles
  if (refPath[bubble] < 0) return '–'
  return `${splitPathName(graph.pathNames[refPath[bubble]]).sequence}:${formatCount(refStart[bubble] + 1)}`
}

function exampleRegion(graph: GraphData): string {
  const { refPath, refStart } = graph.bubbles
  const bubble = refPath.findIndex(path => path >= 0)
  const start = Math.floor(refStart[bubble] / 1000) * 1000
  return `${splitPathName(graph.pathNames[refPath[bubble]]).sequence}:${start + 1}-${start + 10_000}`
}
