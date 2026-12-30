import { type GraphData, nodeName } from '../src/graph'
import { GraphReader } from '../src/graphReader'

export function gfaFile(content: string | Uint8Array, name = 'test.gfa'): File {
  return new File([content as BlobPart], name)
}

export async function openText(text: string, pieceBytes?: number) {
  return GraphReader.open(gfaFile(text), undefined, pieceBytes)
}

export function bubbleEnds(graph: GraphData, bubble: number): string[] {
  const { source, sink } = graph.bubbles
  return [nodeName(graph, source[bubble]), nodeName(graph, sink[bubble])].sort()
}

export function findBubble(graph: GraphData, from: string, to: string): number {
  const wanted = [from, to].sort().join()
  for (let i = 0; i < graph.bubbles.type.length; i++) {
    if (bubbleEnds(graph, i).join() === wanted) return i
  }
  throw new Error(`No bubble between ${from} and ${to}`)
}

export async function cutLines(reader: GraphReader, ...bubbles: number[]) {
  const cut = await reader.cut(Uint32Array.from(bubbles))
  const lines = (await cut.gfa.text()).split('\n').filter(Boolean)
  const of = (kinds: string) => lines.filter(line => kinds.includes(line[0])).sort()
  return { cut, header: of('H'), segments: of('S'), links: of('L'), paths: of('PW') }
}
