// Which bubbles the table shows, and in which order.

import { type BubbleTable, type GraphData, nodeName, splitPathName } from './graph'
import { bubbleType } from './bubbleTypes'

export interface Filter {
  type: number | null
  level: 'all' | 'outermost' | 'nested'
  minBp: number | null
  maxBp: number | null
  region: Region | null
  // Bubbles that hold the node searched for.
  withNode: Uint32Array | null
}

export const NO_FILTER: Filter = {
  type: null,
  level: 'all',
  minBp: null,
  maxBp: null,
  region: null,
  withNode: null,
}

export type SortKey = 'id' | 'position' | 'nodes' | 'bp' | 'depth'

export interface Sort {
  key: SortKey
  descending: boolean
}

export interface Region {
  sequence: string
  // 0-based, end excluded.
  start: number
  end: number
}

// "chr22:1,000-2,000", "chr22:1,000" or "chr22", for a sequence the graph's
// reference has. Anything else is null, and taken as a node name.
export function parseRegion(text: string, graph: GraphData): Region | null {
  const match = /^(.+):([\d,]+)(?:-([\d,]+))?$/.exec(text.trim())
  const sequence = match ? match[1] : text.trim()
  const known = [...new Set(graph.bubbles.refPath)].some(
    path => path >= 0 && isSequence(graph.pathNames[path], sequence),
  )
  if (!known) return null
  if (!match) return { sequence, start: 0, end: Infinity }
  const number = (digits: string) => Number(digits.replaceAll(',', ''))
  const start = Math.max(0, number(match[2]) - 1)
  return { sequence, start, end: match[3] ? number(match[3]) : start + 1 }
}

function isSequence(pathName: string, sequence: string): boolean {
  return pathName === sequence || splitPathName(pathName).sequence === sequence
}

export function selectRows(graph: GraphData, filter: Filter, sort: Sort): Uint32Array<ArrayBuffer> {
  const { type, depth, insideBp, refPath, refStart, refEnd } = graph.bubbles
  const { region, minBp, maxBp } = filter
  const inRegion = region && graph.pathNames.map(name => isSequence(name, region.sequence))
  const candidates = filter.withNode ?? type.keys()
  const rows = new Uint32Array(filter.withNode?.length ?? type.length)
  let count = 0
  for (const i of candidates) {
    if (filter.type !== null && type[i] !== filter.type) continue
    if (filter.level !== 'all' && depth[i] > 0 !== (filter.level === 'nested')) continue
    if (minBp !== null && insideBp[i] < minBp) continue
    if (maxBp !== null && insideBp[i] > maxBp) continue
    if (region && !(inRegion![refPath[i]] && refStart[i] < region.end && refEnd[i] >= region.start)) continue
    rows[count++] = i
  }
  return sortRows(rows.slice(0, count), graph.bubbles, sort)
}

function sortRows(rows: Uint32Array<ArrayBuffer>, bubbles: BubbleTable, { key, descending }: Sort) {
  if (key === 'id') return descending ? rows.reverse() : rows
  if (key === 'position') {
    const { refPath, refStart } = bubbles
    const direction = descending ? -1 : 1
    // Bubbles off the reference always go last.
    return rows.sort((a, b) => {
      if (refPath[a] !== refPath[b]) {
        if (refPath[a] < 0 || refPath[b] < 0) return refPath[b] - refPath[a]
        return direction * (refPath[a] - refPath[b])
      }
      return direction * (refStart[a] - refStart[b]) || a - b
    })
  }
  const values = { nodes: bubbles.insideNodes, bp: bubbles.insideBp, depth: bubbles.depth }[key]
  // Value and row in one number, which sorts a million rows several times
  // faster than comparing pairs. The numbers stay below 2 to the power of 53.
  const total = bubbles.type.length
  let largest = 0
  for (const i of rows) largest = Math.max(largest, values[i])
  const keys = Float64Array.from(rows, i => (descending ? largest - values[i] : values[i]) * total + i).sort()
  keys.forEach((value, k) => (rows[k] = value % total))
  return rows
}

// The table as a file. Lines are made in pieces, as there can be a million.
export function tableToTsv(graph: GraphData, rows: Uint32Array): Blob {
  const { type, hasCycle, hasInversion, source, sink, insideNodes, insideBp } = graph.bubbles
  const { depth, parent, chain, refPath, refStart, refEnd } = graph.bubbles
  const parts = [
    'id\ttype\tcycle\tinversion\tsource\tsink\tnodes_inside\tbp_inside\tdepth\tparent_id\tchain_id\tref_path\tref_start\tref_end\n',
  ]
  const linesPerPart = 10_000
  for (let from = 0; from < rows.length; from += linesPerPart) {
    let text = ''
    for (const i of rows.subarray(from, from + linesPerPart)) {
      const position =
        refPath[i] < 0 ? '\t\t' : `${graph.pathNames[refPath[i]]}\t${refStart[i]}\t${refEnd[i]}`
      text += `${i + 1}\t${bubbleType(type[i]).key}\t${hasCycle[i] === 1}\t${hasInversion[i] === 1}\t`
      text += `${nodeName(graph, source[i])}\t${nodeName(graph, sink[i])}\t`
      text += `${insideNodes[i]}\t${insideBp[i]}\t${depth[i]}\t${parent[i] < 0 ? '' : parent[i] + 1}\t`
      text += `${chain[i] || ''}\t${position}\n`
    }
    parts.push(text)
  }
  return new Blob(parts, { type: 'text/tab-separated-values' })
}
