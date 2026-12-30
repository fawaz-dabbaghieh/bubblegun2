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

const { BUBBLEGUN_CLI: cli, BUBBLEGUN_GRAPHS: folder } = process.env
const files = cli && folder ? readdirSync(folder).filter(name => /\.gfa(\.gz)?$/.test(name)) : []

interface CliBubble {
  type: string
  ends: string[]
  inside: string[]
}

describe.skipIf(files.length === 0)('the same bubbles as the command-line tool', () => {
  it.each(files)('%s', async name => {
    const path = join(folder!, name)
    const output = mkdtempSync(join(tmpdir(), 'bubblegun-'))
    let chains: { bubbles: CliBubble[] }[]
    try {
      const json = join(output, 'bubbles.json')
      execFileSync(cli!, ['-g', path, '--log_file', join(output, 'log'), 'bchains', '--bubble_json', json])
      chains = Object.values(JSON.parse(readFileSync(json, 'utf8')))
    } finally {
      rmSync(output, { recursive: true })
    }
    const { graph } = await GraphReader.open(new File([await openAsBlob(path)], name))

    const line = (type: string, ends: string[], inside: number) => `${type} ${[...ends].sort().join(' ')} ${inside}`
    const { type, source, sink, chain, insideNodes } = graph.bubbles
    const ours: string[] = []
    type.forEach((t, i) => {
      // The tool does not write bubbles of circular chains.
      if (chain[i] === 0) return
      ours.push(line(BUBBLE_TYPES[t].key, [nodeName(graph, source[i]), nodeName(graph, sink[i])], insideNodes[i]))
    })
    const theirs = chains.flatMap(({ bubbles }) =>
      bubbles.map(bubble => line(bubble.type, bubble.ends, bubble.inside.length)),
    )
    console.log(`${name}: ${ours.length} bubbles in ${graph.chains.bp.length} chains`)
    expect(graph.chains.bp.length).toBe(chains.length)
    // Not toEqual on the lists, which takes minutes when they differ.
    expect(ours.sort().join('\n') === theirs.sort().join('\n')).toBe(true)
  })
})
