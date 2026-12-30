// Reads a graph file piece by piece into BubbleGun2, and cuts bubbles out of
// it. Only the topology is kept in memory: to cut a bubble out, the parts of
// the file it needs are read again. Runs in the worker (and in the tests).

import type { Cut, GraphData, Progress } from './graph'
import createBubbleGun, { type BubbleGunModule, type Session } from './wasm/bubblegun.js'

const PIECE_BYTES = 4 * 1024 * 1024
// How much of a plain file is asked for at once when a cut needs many places.
const BATCH_BYTES = 32 * 1024 * 1024
const BATCH_RANGES = 256

type OnProgress = (progress: Progress) => void

function check(error: string) {
  if (error) throw new Error(error)
}

export class GraphReader {
  private constructor(
    private module: BubbleGunModule,
    private session: Session,
    private file: File,
    private pieceBytes: number,
  ) {}

  static async open(
    file: File,
    onProgress: OnProgress = () => {},
    // Smaller in the tests, to cut lines anywhere.
    pieceBytes = PIECE_BYTES,
  ): Promise<{ reader: GraphReader; graph: GraphData }> {
    const started = performance.now()
    onProgress({ step: 'reading', fraction: 0 })
    const module = await createBubbleGun({ print: () => {} })
    const session = new module.Session()
    const reader = new GraphReader(module, session, file, pieceBytes)

    await reader.eachPiece(offset => {
      check(session.readGraph())
      onProgress({ step: 'reading', fraction: offset / file.size })
      return true
    })
    check(session.finishGraph())
    onProgress({ step: 'searching', fraction: null })
    check(session.findBubbles())

    const graph: GraphData = {
      fileName: file.name,
      ...session.graphSummary(),
      bubbles: session.bubbleTable(),
      chains: session.chainTable(),
      seconds: (performance.now() - started) / 1000,
      memoryBytes: module.memoryUsed(),
    }
    return { reader, graph }
  }

  bubblesWithNode(name: string): Uint32Array<ArrayBuffer> {
    return this.session.bubblesWithNode(name)
  }

  async cut(bubbles: Uint32Array, onProgress: OnProgress = () => {}): Promise<Cut> {
    const { session, file } = this
    // Segments, links and paths, which end up one after the other.
    const parts: BlobPart[][] = [[], [], []]
    const take = (cut: Uint8Array<ArrayBuffer>[]) =>
      cut.forEach((part, i) => {
        if (part.length) parts[i].push(new Blob([part]))
      })

    onProgress({ step: 'cutting', fraction: 0 })
    check(session.startCut(bubbles))
    if (session.isGzip()) {
      // A gzip file has to be unpacked from its start.
      await this.eachPiece(offset => {
        check(session.readCut(0))
        take(session.takeCut())
        onProgress({ step: 'cutting', fraction: offset / file.size })
        return !session.cutIsComplete()
      })
    } else {
      const ranges = session.cutRanges()
      for (let i = 0; i < ranges.length; ) {
        const batch: Promise<ArrayBuffer>[] = []
        const first = i
        for (let bytes = 0; i < ranges.length && bytes < BATCH_BYTES && batch.length < BATCH_RANGES; i += 2) {
          batch.push(file.slice(ranges[i], ranges[i] + ranges[i + 1]).arrayBuffer())
          bytes += ranges[i + 1]
        }
        const read = await Promise.all(batch)
        read.forEach((piece, k) => {
          this.give(piece)
          check(session.readCut(ranges[first + 2 * k]))
        })
        take(session.takeCut())
        onProgress({ step: 'cutting', fraction: i / ranges.length })
      }
    }

    const { rest, header, nodes, links, paths } = session.finishCut()
    take(rest)
    return { gfa: new Blob([header, ...parts.flat()], { type: 'text/plain' }), nodes, links, paths }
  }

  get memoryBytes(): number {
    return this.module.memoryUsed()
  }

  private give(piece: ArrayBuffer) {
    this.session.input(piece.byteLength).set(new Uint8Array(piece))
  }

  // Hands the file to the session in pieces, until onPiece returns false. The
  // next piece is read while the last one is worked on.
  private async eachPiece(onPiece: (offset: number) => boolean) {
    const { file, pieceBytes } = this
    const read = (offset: number) => file.slice(offset, offset + pieceBytes).arrayBuffer()
    let next = read(0)
    for (let offset = 0; offset < file.size; offset += pieceBytes) {
      const piece = await next
      next = read(offset + pieceBytes)
      // A piece that is not used, or fails, must not count as an error here.
      next.catch(() => {})
      this.give(piece)
      if (!onPiece(Math.min(offset + pieceBytes, file.size))) return
    }
  }
}
