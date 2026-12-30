// A small made-up graph to try the page with: eight haplotypes of one 60 kb
// region with SNPs, insertions, deletions, and larger variants that hold
// others. One haplotype has a stretch twice, and passes its bubbles twice.

// Nodes by their index; the ways through one variant are lists of them.
type Step = number
type Alleles = Step[][]

// The same numbers on every visit.
function randomNumbers(seed: number) {
  return () => {
    seed = (seed + 0x6d2b79f5) | 0
    let t = Math.imul(seed ^ (seed >>> 15), 1 | seed)
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
}

const HAPLOTYPES = ['REF#0', 'S1#1', 'S1#2', 'S2#1', 'S2#2', 'S3#1', 'S3#2', 'S4#1']
const VARIANTS = 160
// The stretch that the last haplotype has twice, in variants.
const TWICE = { from: 60, to: 64 }

export function exampleGfa(): string {
  const random = randomNumbers(7)
  const between = (low: number, high: number) => low + Math.floor(random() * (high - low + 1))
  const sequences: string[] = []
  const node = (length: number): Step =>
    sequences.push(Array.from({ length }, () => 'ACGT'[between(0, 3)]).join('')) - 1

  const snp = (): Alleles => [[node(1)], [node(1)]]
  const optional = (length: number): Alleles => [[], [node(length)]]
  // A long allele with variants of its own, against a short one or none.
  const nested = (): Alleles => {
    const inner = Array.from({ length: between(2, 5) }, () =>
      random() < 0.7 ? snp() : optional(between(2, 40)),
    )
    const spacers = [...inner, null].map(() => node(between(30, 300)))
    const way = (pick: number) =>
      spacers.flatMap((spacer, i) => [spacer, ...(inner[i]?.[(pick >> i) & 1] ?? [])])
    return [way(0), way(1), way(2), random() < 0.5 ? [] : [node(between(20, 200))]]
  }

  // Each haplotype's nodes, one list per variant.
  const ways: Step[][][] = HAPLOTYPES.map(() => [])
  for (let i = 0; i < VARIANTS; i++) {
    const kind = random()
    const alleles = kind < 0.6 ? snp() : kind < 0.85 ? optional(between(1, 60)) : nested()
    const spacer = node(between(20, 600))
    ways.forEach((way, h) => {
      const allele = h === 0 ? alleles[0] : alleles[between(0, alleles.length - 1)]
      way.push([spacer, ...allele])
    })
  }
  const last = node(200)
  const duplicated = ways[ways.length - 1]
  duplicated.splice(TWICE.to, 0, ...duplicated.slice(TWICE.from, TWICE.to))

  const links = new Set<string>()
  const walks = ways.map((way, h) => {
    const steps = [...way.flat(), last]
    for (let i = 1; i < steps.length; i++) links.add(`L\t${steps[i - 1] + 1}\t+\t${steps[i] + 1}\t+\t0M`)
    const length = steps.reduce((sum, step) => sum + sequences[step].length, 0)
    const [sample, haplotype] = HAPLOTYPES[h].split('#')
    return `W\t${sample}\t${haplotype}\tchrDemo\t0\t${length}\t>${steps.map(step => step + 1).join('>')}`
  })
  return [
    'H\tVN:Z:1.1\tRS:Z:REF',
    ...sequences.map((sequence, i) => `S\t${i + 1}\t${sequence}`),
    ...links,
    ...walks,
    '',
  ].join('\n')
}
