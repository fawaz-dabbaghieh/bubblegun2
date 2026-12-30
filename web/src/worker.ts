// Runs BubbleGun2 beside the page, so that the page stays usable.

import { GraphReader } from './graphReader'
import type { Progress } from './graph'

export type Request =
  | { kind: 'open'; file: File }
  | { kind: 'cut'; bubbles: Uint32Array<ArrayBuffer> }
  | { kind: 'withNode'; name: string }

export type Response =
  | { id: number; progress: Progress }
  | { id: number; result: unknown }
  | { id: number; error: string }

let reader: GraphReader | null = null

async function answer(request: Request, onProgress: (progress: Progress) => void) {
  if (request.kind === 'open') {
    const opened = await GraphReader.open(request.file, onProgress)
    reader = opened.reader
    return opened.graph
  }
  if (!reader) throw new Error('No graph is open.')
  return request.kind === 'cut'
    ? reader.cut(request.bubbles, onProgress)
    : reader.bubblesWithNode(request.name)
}

function explain(error: unknown): string {
  const { name = '', message = String(error) } = error instanceof Error ? error : {}
  if (/out of memory|OOM|allocation|memory access|array length/i.test(message) || name === 'RangeError') {
    return (
      'This graph needs more memory than the browser can give to a page (4 GB). ' +
      'Try one chromosome or region at a time, or use the BubbleGun2 command-line tool.'
    )
  }
  if (name === 'NotReadableError' || name === 'NotFoundError') {
    return 'The file can no longer be read. Was it moved or changed? Please open it again.'
  }
  return message
}

// The arrays are handed over instead of copied.
function buffersOf(value: unknown): ArrayBuffer[] {
  if (ArrayBuffer.isView(value)) return [value.buffer as ArrayBuffer]
  if (value && Object.getPrototypeOf(value) === Object.prototype) {
    return Object.values(value).flatMap(buffersOf)
  }
  return []
}

self.onmessage = async (event: MessageEvent<Request & { id: number }>) => {
  const { id } = event.data
  const send = (response: Response, buffers: ArrayBuffer[] = []) => self.postMessage(response, { transfer: buffers })
  let lastProgress = 0
  try {
    const result = await answer(event.data, progress => {
      // Often enough to look smooth.
      const now = performance.now()
      if (now - lastProgress < 50 && progress.step === 'reading') return
      lastProgress = now
      send({ id, progress })
    })
    send({ id, result }, buffersOf(result))
  } catch (error) {
    send({ id, error: explain(error) })
  }
}
