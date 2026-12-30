import { beforeAll, describe, expect, it } from 'vitest'
import { exampleGfa } from '../src/exampleGraph'
import type { GraphData } from '../src/graph'
import { NO_FILTER, parseRegion, selectRows, tableToTsv } from '../src/rows'
import { countDepths, countSizes, countTypes, longestChains, bubblesOfChain } from '../src/statistics'
import { openText } from './helpers'

let graph: GraphData
beforeAll(async () => {
  graph = (await openText(exampleGfa())).graph
})

const sum = (values: number[]) => values.reduce((total, value) => total + value, 0)

describe('rows of the table', () => {
  it('filters', () => {
    const { type, depth, insideBp } = graph.bubbles
    const sort = { key: 'id', descending: false } as const
    const all = selectRows(graph, NO_FILTER, sort)
    expect([...all]).toEqual([...type.keys()])
    const some = selectRows(graph, { ...NO_FILTER, type: 0, level: 'nested', minBp: 2, maxBp: 2 }, sort)
    expect(some.length).toBeGreaterThan(5)
    expect([...some]).toEqual([...all].filter(i => type[i] === 0 && depth[i] > 0 && insideBp[i] === 2))
    expect([...selectRows(graph, { ...NO_FILTER, withNode: Uint32Array.of(3, 5) }, sort)]).toEqual([3, 5])
  })

  it('finds regions of the reference', () => {
    const { refPath, refStart, refEnd } = graph.bubbles
    expect(parseRegion('chrDemo:1,001-5,000', graph)).toEqual({ sequence: 'chrDemo', start: 1000, end: 5000 })
    expect(parseRegion('REF#0#chrDemo', graph)).toMatchObject({ start: 0, end: Infinity })
    expect(parseRegion('chr1:1-10', graph)).toBeNull()
    expect(parseRegion('12', graph)).toBeNull()
    const region = parseRegion('chrDemo:1,001-5,000', graph)
    const rows = selectRows(graph, { ...NO_FILTER, region }, { key: 'position', descending: false })
    expect(rows.length).toBeGreaterThan(3)
    expect([...rows].sort((a, b) => a - b)).toEqual(
      [...refPath.keys()].filter(i => refPath[i] >= 0 && refStart[i] < 5000 && refEnd[i] >= 1000),
    )
  })

  it.each(['nodes', 'bp', 'depth', 'position'] as const)('sorts by %s', key => {
    const { insideNodes, insideBp, depth, refPath, refStart } = graph.bubbles
    const value = (i: number) =>
      key === 'position' ? refStart[i] : { nodes: insideNodes, bp: insideBp, depth }[key][i]
    for (const descending of [false, true]) {
      const rows = [...selectRows(graph, NO_FILTER, { key, descending })]
      expect(new Set(rows).size).toBe(graph.bubbles.type.length)
      const placed = key === 'position' ? rows.filter(i => refPath[i] >= 0) : rows
      expect(rows.slice(0, placed.length)).toEqual(placed)
      for (let k = 1; k < placed.length; k++) {
        const step = value(placed[k]) - value(placed[k - 1])
        expect(descending ? -step : step).toBeGreaterThanOrEqual(0)
        if (step === 0) expect(placed[k]).toBeGreaterThan(placed[k - 1])
      }
    }
  })

  it('writes the table as a file', async () => {
    const lines = (await tableToTsv(graph, Uint32Array.of(2, 0)).text()).trimEnd().split('\n')
    expect(lines).toHaveLength(3)
    expect(new Set(lines.map(line => line.split('\t').length))).toEqual(new Set([14]))
    expect(lines[1].startsWith('3\t')).toBe(true)
  })
})

describe('statistics', () => {
  it('counts every bubble once', () => {
    const total = graph.bubbles.type.length
    expect(sum(countTypes(graph).map(({ count }) => count))).toBe(total)
    expect(sum(countDepths(graph).map(({ count }) => count))).toBe(total)
    expect(sum(countSizes(graph).map(({ count }) => count))).toBe(total)
  })

  it('puts sizes in the right class', () => {
    const sizes = [0, 1, 2, 4, 5, 9, 10, 19, 20, 49, 50, 99, 100, 1000, 1999, 2000, 999_999, 1_000_000]
    const classes = countSizes({ bubbles: { insideBp: Float64Array.from(sizes) } } as unknown as GraphData)
    for (const { from, to, count } of classes) {
      expect(count).toBe(sizes.filter(size => Math.max(size, 1) >= from && size <= to).length)
    }
    expect(classes[classes.length - 1]).toMatchObject({ from: 1_000_000, to: 1_999_999 })
  })

  it('lists the longest chains', () => {
    const [first, second] = longestChains(graph, 'bp', 5)
    expect(first.bp).toBeGreaterThanOrEqual(second.bp)
    expect(bubblesOfChain(graph, first.id)).toHaveLength(first.bubbles)
    expect(first.position!.end).toBeGreaterThan(first.position!.start)
  })
})
