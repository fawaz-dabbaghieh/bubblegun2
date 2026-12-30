const trim = (value: number, digits: number) => value.toFixed(digits).replace(/\.?0+$/, '')

export function formatCount(value: number): string {
  return value.toLocaleString('en-US')
}

export function formatBp(value: number): string {
  if (value >= 1e9) return `${trim(value / 1e9, 2)} Gb`
  if (value >= 1e6) return `${trim(value / 1e6, 2)} Mb`
  if (value >= 1e4) return `${trim(value / 1e3, 1)} kb`
  return `${formatCount(value)} bp`
}

export function formatPercent(value: number): string {
  if (value > 0 && value < 0.1) return '<0.1%'
  if (value > 99.9 && value < 100) return '>99.9%'
  return `${trim(value, 1)}%`
}

export function plural(count: number, one: string, many = `${one}s`): string {
  return `${formatCount(count)} ${count === 1 ? one : many}`
}
