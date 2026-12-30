// The kinds of bubbles, in the order of BubbleGun2's BubbleType enum
// (src/bubbles/bubbles.h). To show a new kind, add it here at its place.

export interface BubbleType {
  // As in the command-line tool's output.
  key: string
  name: string
  description: string
  // Checked for colour-blind readers in this order, on both backgrounds. The
  // next ones are #f2a600/#d28e05, #ee7fac/#e24d8b and #008a17/#0aac23.
  light: string
  dark: string
}

export const BUBBLE_TYPES: BubbleType[] = [
  {
    key: 'simple',
    name: 'Simple bubble',
    description: 'Two versions of one short stretch, such as a SNP.',
    light: '#257de0',
    dark: '#338ced',
  },
  {
    key: 'super',
    name: 'Superbubble',
    description: 'A larger variable region. Other bubbles can lie inside it.',
    light: '#f47230',
    dark: '#e76624',
  },
  {
    key: 'insertion',
    name: 'Insertion',
    description: 'A stretch that some haplotypes have and others lack.',
    light: '#00b894',
    dark: '#00a888',
  },
]

const UNKNOWN: BubbleType = {
  key: 'other',
  name: 'Other',
  description: 'A kind of bubble this page does not know yet.',
  light: '#666666',
  dark: '#9c9c9c',
}

export function bubbleType(index: number): BubbleType {
  return BUBBLE_TYPES[index] ?? UNKNOWN
}
