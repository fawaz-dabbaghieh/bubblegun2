// A slow and simple version of the cut, to compare with: everything in memory,
// links as strings, and the bubble found again by walking from its end.

export interface NaiveBubble {
  nodes: Set<string>
  inside: Set<string>
  // Both ways round, as "a+>b+".
  links: Set<string>
}

const flip = (step: string) => step.slice(0, -1) + (step.endsWith('+') ? '-' : '+')

export class NaiveGraph {
  segments = new Map<string, { line: string; length: number }>()
  links: { line: string; from: string; to: string; overlap: number }[] = []
  paths: { fields: string[]; steps: string[] }[] = []

  constructor(text: string) {
    for (const line of text.split('\n')) {
      const fields = line.split('\t')
      if (fields[0] === 'S') {
        this.segments.set(fields[1], { line, length: fields[2].length })
      } else if (fields[0] === 'L') {
        this.links.push({
          line,
          from: fields[1] + fields[2],
          to: fields[3] + fields[4],
          overlap: parseInt(fields[5]) || 0,
        })
      } else if (fields[0] === 'P') {
        this.paths.push({ fields, steps: fields[2].split(',') })
      } else if (fields[0] === 'W') {
        const steps = [...fields[6].matchAll(/([<>])([^<>]+)/g)].map(m => m[2] + (m[1] === '>' ? '+' : '-'))
        this.paths.push({ fields, steps })
      }
    }
  }

  // Steps that can follow this one.
  private next(step: string): string[] {
    return this.links.flatMap(({ from, to }) => [
      ...(from === step ? [to] : []),
      ...(flip(to) === step ? [flip(from)] : []),
    ])
  }

  // Every region between the two nodes that can only be left through them, with
  // this many nodes inside. There can be two, on a circle. A hairpin has the
  // same node on both sides.
  bubbles(source: string, sink: string, insideNodes: number): NaiveBubble[] {
    const found: NaiveBubble[] = []
    for (const start of [source + '+', source + '-']) {
      const inside = new Set<string>()
      const links = new Set<string>()
      // Steps that come out of the region onto one of its ends.
      const reached = new Set([flip(start)])
      const open = [start]
      for (let step = open.pop(); step; step = open.pop()) {
        for (const to of this.next(step)) {
          links.add(`${step}>${to}`).add(`${flip(to)}>${flip(step)}`)
          const node = to.slice(0, -1)
          if (node === source || node === sink) {
            // Everything on this side of the end is in the region.
            if (!reached.has(to)) open.push(flip(to))
            reached.add(to)
          } else if (!inside.has(node)) {
            inside.add(node)
            open.push(to, flip(to))
          }
        }
      }
      const reachedNodes = [...reached].map(step => step.slice(0, -1)).sort()
      if (inside.size === insideNodes && reachedNodes.join() === [...new Set([source, sink])].sort().join()) {
        found.push({ nodes: new Set([source, sink, ...inside]), inside, links })
      }
    }
    return found
  }

  cut(bubbles: NaiveBubble[]) {
    const has = (what: 'nodes' | 'inside' | 'links', value: string) => bubbles.some(bubble => bubble[what].has(value))
    const paths: string[] = []
    for (const { fields, steps } of this.paths) {
      let start = fields[0] === 'W' ? Number(fields[4]) : 0
      let piece: string[] = []
      let pieceStart = 0
      let position = start
      const endPiece = () => {
        if (piece.length > 1 || (piece.length === 1 && has('inside', piece[0].slice(0, -1)))) {
          paths.push(
            fields[0] === 'W'
              ? [...fields.slice(0, 4), pieceStart, position, piece.map(s => (s.endsWith('+') ? '>' : '<') + s.slice(0, -1)).join('')].join('\t')
              : `P\t${fields[1]}:${pieceStart}-${position}\t${piece.join()}\t*`,
          )
        }
        piece = []
      }
      steps.forEach((step, i) => {
        const node = step.slice(0, -1)
        if (i > 0) {
          const last = steps[i - 1]
          const link = this.links.find(
            ({ from, to }) => (from === last && to === step) || (from === flip(step) && to === flip(last)),
          )
          if (!has('links', `${last}>${step}`)) endPiece()
          start = position - (link?.overlap ?? 0)
        }
        if (has('nodes', node)) {
          if (piece.length === 0) pieceStart = start
          piece.push(step)
        }
        position = start + this.segments.get(node)!.length
      })
      endPiece()
    }
    return {
      segments: [...this.segments].filter(([name]) => has('nodes', name)).map(([, { line }]) => line).sort(),
      links: this.links.filter(({ from, to }) => has('links', `${from}>${to}`)).map(({ line }) => line).sort(),
      paths: paths.sort(),
    }
  }
}
