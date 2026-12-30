import { useState } from 'react'
import { formatCount, formatPercent } from '../format'
import { largest, sizeClassName, type SizeClass } from '../statistics'

export interface Bar {
  name: string
  count: number
  description?: string
  // A CSS colour, or the default one.
  color?: string
}

// One bar per line with its count, and its share of the total when pointed at.
// Compact puts the names beside the bars instead of above them.
export function BarList({ bars, isCompact = false }: { bars: Bar[]; isCompact?: boolean }) {
  const most = largest(bars.map(bar => bar.count))
  const total = bars.reduce((sum, bar) => sum + bar.count, 0)
  return (
    <dl className={isCompact ? 'bar-list compact' : 'bar-list'}>
      {bars.map(({ name, count, description, color }) => (
        <div key={name} title={`${name}: ${formatCount(count)} (${formatPercent((100 * count) / (total || 1))})`}>
          <dt>{name}</dt>
          <dd>
            {count > 0 && (
              <span className="bar" style={{ width: `${(70 * count) / most}%`, background: color }} />
            )}
            <span className="bar-value">{formatCount(count)}</span>
          </dd>
          {description && <dd className="hint">{description}</dd>}
        </div>
      ))}
    </dl>
  )
}

// Columns on a log scale, because there are often a million small bubbles and
// only a few large ones. A count of 1 still has some height.
export function SizeChart({ sizes }: { sizes: SizeClass[] }) {
  const [pointed, setPointed] = useState<number | null>(null)
  const top = Math.max(1, Math.ceil(Math.log10(largest(sizes.map(size => size.count)) || 1)))
  const floor = -0.25
  const heightOf = (count: number) => (100 * (Math.log10(count) - floor)) / (top - floor)
  const ticks = Array.from({ length: top + 1 }, (_, power) => 10 ** power)
  const tickName = (value: number) => (value >= 1e6 ? `${value / 1e6}M` : value >= 1e4 ? `${value / 1e3}K` : formatCount(value))
  const sizeName = (bp: number) => (bp >= 1e6 ? `${bp / 1e6} Mb` : bp >= 1e3 ? `${bp / 1e3} kb` : `${bp} bp`)

  return (
    <figure className="size-chart">
      <div className="size-plot">
        {ticks.map(value => (
          <div key={value} className="size-tick" style={{ bottom: `${heightOf(value)}%` }}>
            <span>{tickName(value)}</span>
          </div>
        ))}
        <div className="size-columns">
          {sizes.map((size, i) => (
            <div
              key={size.from}
              className="size-column"
              tabIndex={size.count > 0 ? 0 : -1}
              role="img"
              aria-label={`${sizeClassName(size)}: ${formatCount(size.count)} bubbles`}
              onPointerEnter={() => setPointed(i)}
              onPointerLeave={() => setPointed(null)}
              onFocus={() => setPointed(i)}
              onBlur={() => setPointed(null)}
            >
              {size.count > 0 && <div style={{ height: `${heightOf(size.count)}%` }} />}
              {/* Decades: every third class starts one. */}
              {i % 3 === 0 && (sizes.length < 16 || i % 6 === 0) && <span>{sizeName(size.from)}</span>}
            </div>
          ))}
        </div>
      </div>
      <figcaption className="hint">
        {pointed === null ? (
          'Sequence inside each bubble. Each line up means 10 times as many bubbles.'
        ) : (
          <>
            <strong>{formatCount(sizes[pointed].count)}</strong> bubbles with {sizeClassName(sizes[pointed])} inside
          </>
        )}
      </figcaption>
      <details>
        <summary>Show as table</summary>
        <table className="small-table">
          <thead>
            <tr>
              <th>Sequence inside</th>
              <th className="numeric">Bubbles</th>
            </tr>
          </thead>
          <tbody>
            {sizes.map(size => (
              <tr key={size.from}>
                <td>{sizeClassName(size)}</td>
                <td className="numeric">{formatCount(size.count)}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </details>
    </figure>
  )
}
