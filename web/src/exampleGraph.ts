// A small made-up graph to try the page with: eight haplotypes of one region
// with SNPs, insertions, deletions, and larger variants that hold others. Some
// haplotypes have a stretch turned around, and one has a stretch twice.

// A node by its index, or ~index when it is passed in reverse.
type Step = number
// The ways through one variant.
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

const turned = (steps: Step[]) => steps.map(step => ~step).reverse()

const HAPLOTYPES = ['REF#0', 'S1#1', 'S1#2', 'S2#1', 'S2#2', 'S3#1', 'S3#2', 'S4#1']
const VARIANTS = 160
// The stretch that the last haplotype has twice, in variants.
const TWICE = { from: 60, to: 64 }
const INVERSION = 100
// Two copies of one sequence, facing each other, with a stretch between them
// that some haplotypes have turned around. The copies are the same nodes.
const INVERTED_REPEAT = 130

export function exampleGfa(): string {
  const random = randomNumbers(7)
  const between = (low: number, high: number) => low + Math.floor(random() * (high - low + 1))
  const sequences: string[] = []
  const node = (length: number): Step =>
    sequences.push(Array.from({ length }, () => 'ACGT'[between(0, 3)]).join('')) - 1

  const snp = (): Alleles => [[node(1)], [node(1)]]
  const optional = (length: number): Alleles => [[], [node(length)]]
  // A stretch with variants of its own, in three versions.
  const stretch = (): Alleles => {
    const inner = Array.from({ length: between(2, 5) }, () =>
      random() < 0.7 ? snp() : optional(between(2, 40)),
    )
    const spacers = [...inner, null].map(() => node(between(30, 300)))
    return [0, 1, 2].map(pick => spacers.flatMap((spacer, i) => [spacer, ...(inner[i]?.[(pick >> i) & 1] ?? [])]))
  }
  const either = (alleles: Alleles): Alleles => [...alleles, ...alleles.map(turned)]
  const variant = (i: number): Alleles => {
    if (i === INVERSION) return either(stretch())
    if (i === INVERTED_REPEAT) {
      const copy = node(400)
      return either(stretch()).map(middle => [copy, ...middle, ~copy])
    }
    const kind = random()
    if (kind < 0.6) return snp()
    if (kind < 0.85) return optional(between(1, 60))
    return [...stretch(), random() < 0.5 ? [] : [node(between(20, 200))]]
  }

  // Each haplotype's nodes, one list per variant.
  const ways: Step[][][] = HAPLOTYPES.map(() => [])
  for (let i = 0; i < VARIANTS; i++) {
    const alleles = variant(i)
    const spacer = node(between(20, 600))
    ways.forEach((way, h) => {
      const allele = h === 0 ? alleles[0] : alleles[between(0, alleles.length - 1)]
      way.push([spacer, ...allele])
    })
  }
  const last = node(200)
  const duplicated = ways[ways.length - 1]
  duplicated.splice(TWICE.to, 0, ...duplicated.slice(TWICE.from, TWICE.to))

  const index = (step: Step) => (step < 0 ? ~step : step)
  const strand = (step: Step) => (step < 0 ? '-' : '+')
  const links = new Set<string>()
  const walks = ways.map((way, h) => {
    const steps = [...way.flat(), last]
    for (let i = 1; i < steps.length; i++) {
      // A link read from its other end is the same link.
      let [from, to] = [steps[i - 1], steps[i]]
      if (from < 0 && (to < 0 || index(from) > index(to))) [from, to] = [~to, ~from]
      links.add(`L\t${index(from) + 1}\t${strand(from)}\t${index(to) + 1}\t${strand(to)}\t0M`)
    }
    const length = steps.reduce((sum, step) => sum + sequences[index(step)].length, 0)
    const [sample, haplotype] = HAPLOTYPES[h].split('#')
    const walk = steps.map(step => (step < 0 ? '<' : '>') + (index(step) + 1)).join('')
    return `W\t${sample}\t${haplotype}\tchrDemo\t0\t${length}\t${walk}`
  })
  return [
    'H\tVN:Z:1.1\tRS:Z:REF',
    ...sequences.map((sequence, i) => `S\t${i + 1}\t${sequence}`),
    ...links,
    ...walks,
    '',
  ].join('\n')
}
