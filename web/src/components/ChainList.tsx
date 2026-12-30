import { useMemo, useState } from 'react'
import { formatBp, formatCount } from '../format'
import { endNames, type GraphData, splitPathName } from '../graph'
import { longestChains } from '../statistics'

interface ChainListProps {
  graph: GraphData
  onSelect: (chain: number) => void
}

export function ChainList({ graph, onSelect }: ChainListProps) {
  const [by, setBy] = useState<'bp' | 'bubbles'>('bp')
  const chains = useMemo(() => longestChains(graph, by, 8), [graph, by])
  const header = (key: 'bp' | 'bubbles', label: string) => (
    <th className="numeric" aria-sort={by === key ? 'descending' : undefined}>
      <button type="button" onClick={() => setBy(key)}>
        {label}
        {by === key && ' ↓'}
      </button>
    </th>
  )
  return (
    <div className="scroll-x">
      <table className="small-table">
        <thead>
          <tr>
            <th>Chain</th>
            <th>From – to node</th>
            {chains.some(chain => chain.position) && <th>Position</th>}
            {header('bubbles', 'Bubbles')}
            {header('bp', 'Sequence')}
            <th />
          </tr>
        </thead>
        <tbody>
          {chains.map(chain => (
            <tr key={chain.id}>
              <td>{formatCount(chain.id)}</td>
              <td className="ends">{endNames(graph, chain.from, chain.to)}</td>
              {chains.some(({ position }) => position) && (
                <td>
                  {chain.position
                    ? `${splitPathName(graph.pathNames[chain.position.path]).sequence}:` +
                      `${formatCount(chain.position.start + 1)}-${formatCount(chain.position.end)}`
                    : '–'}
                </td>
              )}
              <td className="numeric">{formatCount(chain.bubbles)}</td>
              <td className="numeric">{formatBp(chain.bp)}</td>
              <td>
                <button type="button" className="link" onClick={() => onSelect(chain.id)}>
                  Select
                </button>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  )
}
