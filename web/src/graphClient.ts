// The page's side of the worker. One client per open graph: closing it gives
// back all of its memory.

import type { Cut, GraphData, Progress } from './graph'
import type { Request, Response } from './worker'

interface Pending {
  resolve: (result: never) => void
  reject: (error: Error) => void
  onProgress?: (progress: Progress) => void
}

export class GraphClient {
  private worker = new Worker(new URL('./worker.ts', import.meta.url), { type: 'module' })
  private pending = new Map<number, Pending>()
  private nextId = 0

  constructor() {
    this.worker.onmessage = (event: MessageEvent<Response>) => {
      const response = event.data
      const pending = this.pending.get(response.id)
      if (!pending) return
      if ('progress' in response) {
        pending.onProgress?.(response.progress)
        return
      }
      this.pending.delete(response.id)
      if ('error' in response) pending.reject(new Error(response.error))
      else pending.resolve(response.result as never)
    }
    this.worker.onerror = event => {
      this.fail(event.message || 'BubbleGun2 could not be started in this browser.')
    }
  }

  open(file: File, onProgress: (progress: Progress) => void): Promise<GraphData> {
    return this.ask({ kind: 'open', file }, onProgress)
  }

  cut(bubbles: Uint32Array<ArrayBuffer>, onProgress: (progress: Progress) => void): Promise<Cut> {
    return this.ask({ kind: 'cut', bubbles }, onProgress)
  }

  bubblesWithNode(name: string): Promise<Uint32Array<ArrayBuffer>> {
    return this.ask({ kind: 'withNode', name })
  }

  close() {
    this.worker.terminate()
    this.pending.clear()
  }

  private ask<Result>(request: Request, onProgress?: (progress: Progress) => void): Promise<Result> {
    const id = this.nextId++
    return new Promise<Result>((resolve, reject) => {
      this.pending.set(id, { resolve, reject, onProgress })
      this.worker.postMessage({ ...request, id })
    })
  }

  private fail(message: string) {
    for (const { reject } of this.pending.values()) reject(new Error(message))
    this.pending.clear()
  }
}
