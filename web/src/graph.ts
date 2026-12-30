// A graph's bubbles as the page uses them: typed arrays with one entry per
// bubble, because a chromosome has close to a million.

export interface BubbleTable {
  // Index into BUBBLE_TYPES.
  type: Uint8Array<ArrayBuffer>
  // 1 if a walk inside can pass a node twice, or can turn around.
  hasCycle: Uint8Array<ArrayBuffer>
  hasInversion: Uint8Array<ArrayBuffer>
  // Node indices of the two ends. They are the same for a hairpin.
  source: Uint32Array<ArrayBuffer>
  sink: Uint32Array<ArrayBuffer>
  // The smallest bubble around this one, -1 at the top level.
  parent: Int32Array<ArrayBuffer>
  // How many bubbles this one lies in.
  depth: Uint16Array<ArrayBuffer>
  // 1-based number of its chain, 0 for none.
  chain: Uint32Array<ArrayBuffer>
  insideNodes: Uint32Array<ArrayBuffer>
  insideBp: Float64Array<ArrayBuffer>
  // The stretch between the ends on the reference path (0-based, end
  // excluded). refPath is an index into pathNames, -1 if an end is off it.
  refPath: Int32Array<ArrayBuffer>
  refStart: Uint32Array<ArrayBuffer>
  refEnd: Uint32Array<ArrayBuffer>
}

export interface ChainTable {
  bubbles: Uint32Array<ArrayBuffer>
  // Node indices of the chain's two ends. They are the same if it runs into a
  // hairpin, and NO_NODE if it is circular or has hairpins on both sides.
  from: Uint32Array<ArrayBuffer>
  to: Uint32Array<ArrayBuffer>
  bp: Float64Array<ArrayBuffer>
}

export interface GraphData {
  fileName: string
  nodes: number
  links: number
  bp: number
  // W lines as "sample#haplotype#contig".
  pathNames: string[]
  haplotypes: number
  nodesInBubblesPct: number
  bpInBubblesPct: number
  nodeNames: Uint8Array<ArrayBuffer>
  nodeNameOffsets: Uint32Array<ArrayBuffer>
  bubbles: BubbleTable
  chains: ChainTable
  seconds: number
  memoryBytes: number
}

export interface Cut {
  gfa: Blob
  nodes: number
  links: number
  paths: number
}

export interface Progress {
  step: 'reading' | 'searching' | 'cutting'
  // 0 to 1, or null when it is not known.
  fraction: number | null
}

export const NO_NODE = 0xffffffff

const decoder = new TextDecoder()

export function nodeName(graph: GraphData, node: number): string {
  const { nodeNames, nodeNameOffsets } = graph
  return decoder.decode(nodeNames.subarray(nodeNameOffsets[node], nodeNameOffsets[node + 1]))
}

export function endNames(graph: GraphData, from: number, to: number): string {
  if (from === NO_NODE) return 'no ends'
  return from === to ? nodeName(graph, from) : `${nodeName(graph, from)} – ${nodeName(graph, to)}`
}

// The sample and the sequence of a path name like "CHM13#0#chr22".
export function splitPathName(name: string): { sample: string; sequence: string } {
  const parts = name.split('#')
  return parts.length === 1
    ? { sample: '', sequence: name }
    : { sample: parts[0], sequence: parts[Math.min(2, parts.length - 1)] }
}

// The sample that positions are given on, or null if the graph has none.
export function referenceName(graph: GraphData): string | null {
  const path = graph.bubbles.refPath.find(index => index >= 0)
  if (path === undefined) return null
  const { sample, sequence } = splitPathName(graph.pathNames[path])
  return sample || sequence
}
