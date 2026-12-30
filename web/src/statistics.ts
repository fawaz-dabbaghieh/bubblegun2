// The numbers behind the charts.

import type { GraphData } from './graph'
import { type BubbleType, bubbleType } from './bubbleTypes'
import { formatBp } from './format'

export interface TypeCount {
  index: number
  type: BubbleType
  count: number
  withCycle: number
  withInversion: number
}

// The types the graph has.
export function countTypes({ bubbles }: GraphData): TypeCount[] {
  const counts: TypeCount[] = []
  bubbles.type.forEach((index, i) => {
    counts[index] ??= { index, type: bubbleType(index), count: 0, withCycle: 0, withInversion: 0 }
    counts[index].count++
    counts[index].withCycle += bubbles.hasCycle[i]
    counts[index].withInversion += bubbles.hasInversion[i]
  })
  // Without the gaps left by types that do not come up.
  return counts.filter(Boolean)
}

export interface SizeClass {
  // Smallest and largest size in this class, in bp.
  from: number
  to: number
  count: number
}

// Classes of 1, 2-4, 5-9, 10-19, 20-49 bp and so on: about the same width on a
// log scale.
export function countSizes(graph: GraphData): SizeClass[] {
  const { insideBp } = graph.bubbles
  let largest = 1
  for (const bp of insideBp) largest = Math.max(largest, bp)
  const starts: number[] = []
  for (let power = 1; power <= largest; power *= 10) {
    starts.push(...[1, 2, 5].map(step => step * power).filter(start => start <= largest))
  }
  const classes = starts.map((from, i) => ({ from, to: (starts[i + 1] ?? nextStart(from)) - 1, count: 0 }))
  for (const bp of insideBp) {
    const power = Math.floor(Math.log10(Math.max(bp, 1)) + 1e-9)
    const first = bp / 10 ** power
    classes[power * 3 + (first >= 5 ? 2 : first >= 2 ? 1 : 0)].count++
  }
  return classes
}

function nextStart(start: number): number {
  return String(start).startsWith('2') ? start * 2.5 : start * 2
}

export function sizeClassName({ from, to }: SizeClass): string {
  return from === to ? formatBp(from) : `${formatBp(from)} to ${formatBp(to + 1)}`
}

const DEEPEST_SHOWN = 9

export function countDepths(graph: GraphData): { name: string; count: number }[] {
  const counts: number[] = [0]
  for (const depth of graph.bubbles.depth) {
    const shown = Math.min(depth, DEEPEST_SHOWN)
    counts[shown] = (counts[shown] ?? 0) + 1
  }
  return Array.from(counts, (count = 0, depth) => ({
    name:
      depth === 0
        ? 'Outermost'
        : depth === DEEPEST_SHOWN
          ? `${depth} or more levels in`
          : `${depth} ${depth === 1 ? 'level' : 'levels'} in`,
    count,
  }))
}

export function largest(values: ArrayLike<number> & Iterable<number>): number {
  let result = 0
  for (const value of values) result = Math.max(result, value)
  return result
}

export interface Chain {
  id: number
  bubbles: number
  bp: number
  from: number
  to: number
  // On the reference, if any of its bubbles is.
  position: { path: number; start: number; end: number } | null
}

export function longestChains(graph: GraphData, by: 'bp' | 'bubbles', count: number): Chain[] {
  const { chains, bubbles } = graph
  const values = chains[by]
  const top = Uint32Array.from(values.keys())
    .sort((a, b) => values[b] - values[a] || a - b)
    .slice(0, count)
  const result = Array.from(top, (chain): Chain => ({
    id: chain + 1,
    bubbles: chains.bubbles[chain],
    bp: chains.bp[chain],
    from: chains.from[chain],
    to: chains.to[chain],
    position: null,
  }))
  const byId = new Map(result.map(chain => [chain.id, chain]))
  bubbles.chain.forEach((id, i) => {
    const chain = byId.get(id)
    const path = bubbles.refPath[i]
    if (!chain || path < 0) return
    const [start, end] = [bubbles.refStart[i], bubbles.refEnd[i]]
    if (!chain.position) chain.position = { path, start, end }
    else if (chain.position.path === path) {
      chain.position.start = Math.min(chain.position.start, start)
      chain.position.end = Math.max(chain.position.end, end)
    }
  })
  return result
}

export function bubblesOfChain(graph: GraphData, id: number): number[] {
  const found: number[] = []
  graph.bubbles.chain.forEach((chain, i) => {
    if (chain === id) found.push(i)
  })
  return found
}
