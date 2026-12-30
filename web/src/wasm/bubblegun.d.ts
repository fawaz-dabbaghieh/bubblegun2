// The functions of wasm/bindings.cpp. bubblegun.js and bubblegun.wasm are made
// by wasm/build.sh.

import type { BubbleTable, ChainTable } from '../graph'

// Functions returning a string return an error message, empty if all went well.
export interface Session {
  input(size: number): Uint8Array
  readGraph(): string
  finishGraph(): string
  findBubbles(): string
  isGzip(): boolean
  graphSummary(): {
    nodes: number
    links: number
    bp: number
    pathNames: string[]
    haplotypes: number
    nodesInBubblesPct: number
    bpInBubblesPct: number
    nodeNames: Uint8Array<ArrayBuffer>
    nodeNameOffsets: Uint32Array<ArrayBuffer>
  }
  bubbleTable(): BubbleTable
  chainTable(): ChainTable
  bubblesWithNode(name: string): Uint32Array<ArrayBuffer>
  startCut(bubbles: Uint32Array): string
  cutRanges(): Float64Array
  readCut(offset: number): string
  cutIsComplete(): boolean
  takeCut(): Uint8Array<ArrayBuffer>[]
  finishCut(): {
    rest: Uint8Array<ArrayBuffer>[]
    header: Uint8Array<ArrayBuffer>
    nodes: number
    links: number
    paths: number
  }
}

export interface BubbleGunModule {
  Session: new () => Session
  memoryUsed(): number
}

export default function createBubbleGun(options?: {
  print?: (text: string) => void
  printErr?: (text: string) => void
}): Promise<BubbleGunModule>
