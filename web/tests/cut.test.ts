import { gzipSync } from 'node:zlib'
import { describe, expect, it } from 'vitest'
import { BUBBLE_TYPES, bubbleType } from '../src/bubbleTypes'
import { exampleGfa } from '../src/exampleGraph'
import { nodeName } from '../src/graph'
import { GraphReader } from '../src/graphReader'
import { cutLines, findBubble, gfaFile, openText } from './helpers'
import { NaiveGraph } from './naive'

const LOOP = [
  'S\ta\tAAAA',
  'S\tb\tC',
  'S\tc\tG',
  'S\td\tTT',
  'S\tx\tGGG',
  'L\ta\t+\tb\t+\t0M',
  'L\ta\t+\tc\t+\t0M',
  'L\tb\t+\td\t+\t0M',
  'L\tc\t+\td\t+\t0M',
  'L\td\t+\ta\t+\t0M',
  'L\tx\t+\ta\t+\t0M',
]

describe('cutting a bubble out', () => {
  it('makes one piece for each time a path passes, with its position', async () => {
    const { graph, reader } = await openText(
      [
        ...LOOP,
        'W\ts\t1\tchr1\t1000\t1017\t>x>a>b>d>a>c>d',
        'W\ts\t2\tchr1\t50\t60\t<d<c<a<x',
        // Never inside, and only at one end.
        'W\ts\t3\tchr1\t0\t7\t>x>a',
        // Starts and ends inside.
        'W\ts\t4\tchr1\t0\t7\t>b>d>a>c',
        'P\tname\tx+,a+,c+,d+\t*',
        'P\tchr1:200-210\tx+,a+,c+,d+\t*',
        'P\tchr1[200-210]\td-,b-\t*',
      ].join('\n'),
    )
    const { paths, segments, links, cut } = await cutLines(reader, findBubble(graph, 'a', 'd'))
    expect(paths).toEqual(
      [
        'W\ts\t1\tchr1\t1003\t1010\t>a>b>d',
        'W\ts\t1\tchr1\t1010\t1017\t>a>c>d',
        'W\ts\t2\tchr1\t50\t57\t<d<c<a',
        'W\ts\t4\tchr1\t0\t3\t>b>d',
        'W\ts\t4\tchr1\t3\t8\t>a>c',
        'P\tname:3-10\ta+,c+,d+\t*',
        'P\tchr1:203-210\ta+,c+,d+\t*',
        'P\tchr1:200-203\td-,b-\t*',
      ].sort(),
    )
    // Not x, and not the link back from d to a outside the bubble.
    expect(segments).toEqual(LOOP.slice(0, 4))
    expect(links).toEqual(LOOP.slice(5, 9).sort())
    expect(cut).toMatchObject({ nodes: 4, links: 4, paths: 8 })
  })

  it('takes overlaps between nodes into account', async () => {
    const text = [
      ...LOOP.slice(0, 5).map(line => line.replace(/\t(\w+)$/, '\tACGTACGT')),
      ...LOOP.slice(5).map(line => line.replace('0M', '3M')),
      'P\tp\tx+,a+,b+,d+,a+,c+,d+\t3M,3M,3M,3M,3M,3M',
    ].join('\n')
    const { graph, reader } = await openText(text)
    const { paths } = await cutLines(reader, findBubble(graph, 'a', 'd'))
    // Each node adds 5 bases after the first.
    expect(paths).toEqual(['P\tp:20-38\ta+,c+,d+\t*', 'P\tp:5-23\ta+,b+,d+\t*'])
  })

  it('follows paths into a hairpin and back out of it', async () => {
    const { graph, reader } = await openText(
      [
        'S\tx\tAAA',
        'S\ta\tCC',
        'S\tm\tACGTT',
        'S\ty\tG',
        'L\tx\t+\ta\t+\t0M',
        'L\ta\t+\tm\t+\t0M',
        'L\ta\t+\tm\t-\t0M',
        'L\ta\t-\ty\t+\t0M',
        'W\tref\t0\tchr1\t10\t23\t>x>a>m<a>y',
        'W\ts\t1\tchr1\t0\t13\t>x>a<m<a>y',
        'P\tback\ty-,a+,m+,a-,x-\t*',
      ].join('\n'),
    )
    const hairpin = findBubble(graph, 'a', 'a')
    expect(bubbleType(graph.bubbles.type[hairpin]).key).toBe('hairpin')
    expect(graph.bubbles.hasInversion[hairpin]).toBe(1)
    expect([graph.bubbles.refStart[hairpin], graph.bubbles.refEnd[hairpin]]).toEqual([15, 20])
    const { segments, links, paths } = await cutLines(reader, hairpin)
    expect(segments).toEqual(['S\ta\tCC', 'S\tm\tACGTT'])
    expect(links).toHaveLength(2)
    expect(paths).toEqual([
      'P\tback:1-10\ta+,m+,a-\t*',
      'W\tref\t0\tchr1\t13\t22\t>a>m<a',
      'W\ts\t1\tchr1\t3\t12\t>a<m<a',
    ])
  })

  it('agrees with the simple version on random graphs', async () => {
    const compared = new Map<string, number>()
    for (let seed = 0; seed < 400; seed++) {
      const text = randomGfa(seed)
      const naive = new NaiveGraph(text)
      const file = seed % 3 === 0 ? gfaFile(gzipSync(text)) : gfaFile(text)
      const { graph, reader } = await GraphReader.open(file, undefined, 2 + (seed % 97))
      const { source, sink, insideNodes } = graph.bubbles
      const regions = Array.from(source, (_, i) =>
        naive.bubbles(nodeName(graph, source[i]), nodeName(graph, sink[i]), insideNodes[i]),
      )
      for (let i = 0; i < source.length; i++) {
        const { segments, links, paths } = await cutLines(reader, i)
        expect(regions[i].map(region => naive.cut([region]))).toContainEqual({ segments, links, paths })
        const { key } = bubbleType(graph.bubbles.type[i])
        compared.set(key, (compared.get(key) ?? 0) + 1)
      }
      // All bubbles at once, where each is clear.
      if (source.length > 1 && regions.every(region => region.length === 1)) {
        const { segments, links, paths } = await cutLines(reader, ...source.keys())
        expect({ segments, links, paths }).toEqual(naive.cut(regions.flat()))
      }
    }
    for (const { key } of BUBBLE_TYPES) expect(compared.get(key), key).toBeGreaterThan(50)
  })

  it('gives back the same bubble from the cut', async () => {
    const { graph, reader } = await openText(exampleGfa())
    // The example has every type, and nested bubbles.
    expect(new Set(graph.bubbles.type).size).toBe(BUBBLE_TYPES.length)
    expect(graph.bubbles.depth).toContain(1)
    for (let i = 0; i < graph.bubbles.type.length; i++) {
      const { cut } = await cutLines(reader, i)
      const again = await openText(await cut.gfa.text())
      const ends = [graph.bubbles.source[i], graph.bubbles.sink[i]].map(node => nodeName(graph, node))
      const same = findBubble(again.graph, ends[0], ends[1])
      expect(again.graph.bubbles.insideNodes[same]).toBe(graph.bubbles.insideNodes[i])
      expect(again.graph.bubbles.type[same]).toBe(graph.bubbles.type[i])
      expect([again.graph.bubbles.refStart[same], again.graph.bubbles.refEnd[same]]).toEqual([
        graph.bubbles.refStart[i],
        graph.bubbles.refEnd[i],
      ])
    }
  })
})

// A chain of small variants with a few random links, nodes in random
// orientation, and random walks through it in both directions.
function randomGfa(seed: number): string {
  let state = seed + 1
  const below = (n: number) => {
    state = (Math.imul(state, 1103515245) + 12345) & 0x7fffffff
    return (state >> 8) % n
  }
  const names: string[] = []
  const lines: string[] = []
  const links: [string, string][] = []
  const numeric = seed % 2 === 0
  const overlap = seed % 5 === 0 ? 1 : 0
  const add = () => {
    const name = numeric ? String(names.length * 3 + 5) : `n${names.length}x`
    names.push(name)
    lines.push(`S\t${name}\t${'ACGT'.repeat(3).slice(0, 2 + below(8))}`)
    return name + (below(2) ? '+' : '-')
  }
  let last = [add()]
  for (let i = 0; i < 6 + below(8); i++) {
    const alleles = Array.from({ length: 1 + below(3) }, add)
    for (const from of last) for (const to of alleles) links.push([from, to])
    const skipped = last
    last = [add()]
    for (const from of alleles) links.push([from, last[0]])
    if (skipped.length === 1 && below(3) === 0) links.push([skipped[0], last[0]])
  }
  const turn = (step: string) => step.slice(0, -1) + (step.endsWith('+') ? '-' : '+')
  if (below(3) === 0) {
    const middle = add()
    links.push([last[0], middle], [middle, turn(last[0])])
  }
  const anyStep = () => names[below(names.length)] + (below(2) ? '+' : '-')
  for (let i = below(3); i > 0; i--) links.push([anyStep(), anyStep()])

  const next = new Map<string, string[]>()
  const join = (from: string, to: string) => next.set(from, [...(next.get(from) ?? []), to])
  const written = new Set<string>()
  for (const [from, to] of links) {
    if (written.has(`${from}${to}`)) continue
    written.add(`${from}${to}`).add(`${turn(to)}${turn(from)}`)
    join(from, to)
    join(turn(to), turn(from))
    const [a, b] = below(2) ? [from, to] : [turn(to), turn(from)]
    lines.push(`L\t${a.slice(0, -1)}\t${a.at(-1)}\t${b.slice(0, -1)}\t${b.at(-1)}\t${overlap}M`)
  }
  for (let p = 0; p < 6; p++) {
    const steps = [anyStep()]
    for (let i = below(40); i > 0; i--) {
      const choices = next.get(steps[steps.length - 1])
      if (!choices) break
      steps.push(choices[below(choices.length)])
    }
    lines.push(
      p % 2 && !overlap
        ? `W\ts${p}\t1\tctg\t${p * 100}\t*\t${steps.map(s => (s.endsWith('+') ? '>' : '<') + s.slice(0, -1)).join('')}`
        : `P\tp${p}\t${steps.join()}\t*`,
    )
  }
  if (seed % 7 === 0) lines.reverse()
  return lines.join('\n') + '\n'
}
