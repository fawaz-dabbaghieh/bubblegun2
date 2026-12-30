import { gzipSync } from 'node:zlib'
import { describe, expect, it } from 'vitest'
import { nodeName, referenceName } from '../src/graph'
import { GraphReader } from '../src/graphReader'
import { bubbleEnds, cutLines, findBubble, gfaFile, openText } from './helpers'

// a - SNP (b, c) - d - insertion (e) - f
const SMALL = [
  'H\tVN:Z:1.1\tRS:Z:ref',
  'S\ta\tACGTA',
  'S\tb\tC',
  'S\tc\tG',
  'S\td\t*\tLN:i:20',
  'S\te\tTTT\tdp:f:2.5',
  'S\tf\tAC',
  'L\ta\t+\tb\t+\t0M',
  'L\ta\t+\tc\t+\t0M',
  'L\tb\t+\td\t+\t0M',
  'L\td\t-\tc\t-\t0M',
  'L\td\t+\te\t+\t0M',
  'L\te\t+\tf\t+\t0M',
  'L\td\t+\tf\t+\t0M',
  'W\tref\t0\tchr1\t100\t128\t>a>b>d>f',
  'P\ts1#1#ctg\tf-,e-,d-,c-,a-\t*',
  '',
].join('\n')

describe('reading a graph', () => {
  it('finds the bubbles, chains and totals', async () => {
    const { graph } = await openText(SMALL)
    expect(graph).toMatchObject({ nodes: 6, links: 7, bp: 32, haplotypes: 2, fileName: 'test.gfa' })
    expect(graph.pathNames).toEqual(['ref#0#chr1', 's1#1#ctg'])
    expect(graph.bubbles.type).toHaveLength(2)
    const snp = findBubble(graph, 'a', 'd')
    const insertion = findBubble(graph, 'd', 'f')
    expect(graph.bubbles.type[snp]).toBe(0)
    expect(graph.bubbles.type[insertion]).toBe(2)
    expect(graph.bubbles.insideBp[insertion]).toBe(3)
    expect([...graph.chains.bubbles]).toEqual([2])
    expect(graph.chains.bp[0]).toBe(32)
    expect([nodeName(graph, graph.chains.from[0]), nodeName(graph, graph.chains.to[0])].sort()).toEqual(['a', 'f'])
  })

  it('places bubbles on the reference', async () => {
    const { graph } = await openText(SMALL)
    expect(referenceName(graph)).toBe('ref')
    const snp = findBubble(graph, 'a', 'd')
    const insertion = findBubble(graph, 'd', 'f')
    expect([graph.bubbles.refStart[snp], graph.bubbles.refEnd[snp]]).toEqual([105, 106])
    expect([graph.bubbles.refStart[insertion], graph.bubbles.refEnd[insertion]]).toEqual([126, 126])
  })

  it('gives the same result for any piece size, line order and line ending', async () => {
    const expected = await openText(SMALL)
    const ends = (graph: typeof expected.graph) =>
      Array.from(graph.bubbles.type, (type, i) => `${bubbleEnds(graph, i)} ${type} ${graph.bubbles.refStart[i]}`).sort()
    const wanted = ends(expected.graph)
    const cut = await cutLines(expected.reader, 0, 1)
    for (let pieceBytes = 1; pieceBytes < 40; pieceBytes += 3) {
      for (const text of [SMALL, SMALL.trimEnd(), SMALL.replaceAll('\n', '\r\n')]) {
        const { graph, reader } = await openText(text, pieceBytes)
        expect(ends(graph)).toEqual(wanted)
        expect(await cutLines(reader, 0, 1)).toMatchObject({ segments: cut.segments, links: cut.links, paths: cut.paths })
      }
    }
    // Links and paths before the segments: no positions, but the same pieces.
    const { graph, reader } = await openText(SMALL.trimEnd().split('\n').reverse().join('\n'))
    expect(referenceName(graph)).toBeNull()
    expect(await cutLines(reader, 0, 1)).toMatchObject({ segments: cut.segments, links: cut.links, paths: cut.paths })
  })

  it('reads gzip files, also of several members', async () => {
    const expected = await openText(SMALL)
    const half = Math.floor(SMALL.length / 2)
    const members = [SMALL.slice(0, half), '', SMALL.slice(half)].map(part => gzipSync(part))
    for (const content of [gzipSync(SMALL), Buffer.concat(members), Buffer.concat([...members, Buffer.alloc(9)])]) {
      for (const pieceBytes of [2, 7, 1 << 20]) {
        const { graph, reader } = await GraphReader.open(gfaFile(content), undefined, pieceBytes)
        expect(graph.bubbles).toEqual(expected.graph.bubbles)
        expect(await cutLines(reader, 1)).toMatchObject({
          paths: (await cutLines(expected.reader, 1)).paths,
        })
      }
    }
  })

  it('finds the bubbles a node is part of', async () => {
    const { graph, reader } = await openText(SMALL)
    expect([...reader.bubblesWithNode('b')]).toEqual([findBubble(graph, 'a', 'd')])
    expect(reader.bubblesWithNode('d')).toHaveLength(2)
    expect(reader.bubblesWithNode('nothing')).toHaveLength(0)
  })

  it.each([
    ['>chr1\nACGT\n', /not look like a GFA/],
    ['H\tVN:Z:1.0\n', /no segments/],
    ['H\tVN:Z:2.0\nS\ta\t4\tACGT\n', /GFA 2/],
    ['S\ta\n', /segment line is incomplete/],
    ['S\ta\tA\nS\ta\tC\n', /same name: "a"/],
    ['S\ta\tA\nL\ta\t+\tb\t+\t0M\n', /uses node "b"/],
    ['S\ta\tA\nL\ta\t+\n', /link line is incomplete/],
    ['S\ta\tA\nW\ts\t1\tc\n', /path line is incomplete/],
  ])('explains what is wrong with %j', async (text, message) => {
    await expect(openText(text)).rejects.toThrow(message)
  })

  it('explains what is wrong with a damaged gzip file', async () => {
    const packed = gzipSync(SMALL)
    await expect(GraphReader.open(gfaFile(packed.subarray(0, 60)))).rejects.toThrow(/ends too early/)
    packed.fill(255, 20, 40)
    await expect(GraphReader.open(gfaFile(packed))).rejects.toThrow(/damaged|ends too early/)
  })
})
