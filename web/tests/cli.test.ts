// Compares the page's BubbleGun2 with the command-line tool on real graphs.
// Only runs when told where both are:
//   BUBBLEGUN_CLI=../build/bubblegun_cpp BUBBLEGUN_GRAPHS=/path/to/graphs npm test

import { execFileSync } from 'node:child_process'
import { mkdtempSync, openAsBlob, readdirSync, readFileSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { describe, expect, it } from 'vitest'
import { BUBBLE_TYPES } from '../src/bubbleTypes'
import { nodeName } from '../src/graph'
import { GraphReader } from '../src/graphReader'
import { countTypes } from '../src/statistics'

const { BUBBLEGUN_CLI: cli, BUBBLEGUN_GRAPHS: folder } = process.env
const files = cli && folder ? readdirSync(folder).filter(name => /\.gfa(\.gz)?$/.test(name)) : []

interface CliBubble {
  type: string
  ends: string[]
  inside: string[]
  cycle?: boolean
  inversion?: boolean
}

describe.skipIf(files.length === 0)('the same bubbles as the command-line tool', () => {
  it.each(files)('%s', async name => {
    const path = join(folder!, name)
    const output = mkdtempSync(join(tmpdir(), 'bubblegun-'))
    let chains: { bubbles: CliBubble[] }[]
    try {
      const json = join(output, 'bubbles.json')
      execFileSync(cli!, ['-g', path, '--log_file', join(output, 'log'), 'bchains', '--cyclic', '--bubble_json', json])
      chains = Object.values(JSON.parse(readFileSync(json, 'utf8')))
    } finally {
      rmSync(output, { recursive: true })
    }
    const { graph } = await GraphReader.open(new File([await openAsBlob(path)], name))

    const line = (type: string, ends: string[], inside: number, cycle = false, inversion = false) =>
      `${type} ${[...ends].sort().join(' ')} ${inside} ${cycle} ${inversion}`
    const { type, source, sink, insideNodes, hasCycle, hasInversion } = graph.bubbles
    const ours = Array.from(type, (t, i) =>
      line(
        BUBBLE_TYPES[t].key,
        [nodeName(graph, source[i]), nodeName(graph, sink[i])],
        insideNodes[i],
        hasCycle[i] === 1,
        hasInversion[i] === 1,
      ),
    )
    const theirs = chains.flatMap(({ bubbles }) =>
      bubbles.map(bubble => line(bubble.type, bubble.ends, bubble.inside.length, bubble.cycle, bubble.inversion)),
    )
    const counts = countTypes(graph).map(({ type, count }) => `${count} ${type.key}`)
    console.log(`${name}: ${counts.join(', ')} in ${graph.chains.bp.length} chains`)
    expect(graph.chains.bp.length).toBe(chains.length)
    // Not toEqual on the lists, which takes minutes when they differ.
    expect(ours.sort().join('\n') === theirs.sort().join('\n')).toBe(true)
  })
})
