import { useEffect, useLayoutEffect, useRef, useState } from 'react'

// Browsers cannot scroll much further than this many pixels.
const MAX_HEIGHT = 15_000_000
const EXTRA_ROWS = 10

// Shows only the rows in view of a long table: rows first to last, with empty
// space above and below them. When all rows together would be higher than a
// browser can scroll, scrolling moves faster so that the last row is reached.
export function useVisibleRows(rows: Uint32Array, rowHeight: number) {
  const listRef = useRef<HTMLDivElement>(null)
  const [scrollTop, setScrollTop] = useState(0)
  const [viewHeight, setViewHeight] = useState(600)
  const pendingRow = useRef<number | null>(null)

  const fullHeight = rows.length * rowHeight
  const height = Math.min(fullHeight, MAX_HEIGHT)
  const speed = height > viewHeight ? (fullHeight - viewHeight) / (height - viewHeight) : 1

  useEffect(() => {
    const observer = new ResizeObserver(([entry]) => setViewHeight(entry.contentRect.height))
    if (listRef.current) observer.observe(listRef.current)
    return () => observer.disconnect()
  }, [])

  // Puts the row a third of the way down.
  const scrollTo = (row: number) =>
    listRef.current?.scrollTo({ top: Math.max(0, row * rowHeight - viewHeight / 3) / speed })

  // New rows start from the top, unless one of them was asked for.
  useLayoutEffect(() => {
    scrollTo(pendingRow.current ?? 0)
    pendingRow.current = null
    // Only when the rows change.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [rows])

  const place = Math.min(scrollTop, Math.max(0, height - viewHeight))
  const rowsPlace = place * speed
  const first = Math.max(0, Math.floor(rowsPlace / rowHeight) - EXTRA_ROWS)
  const last = Math.min(rows.length, Math.ceil((rowsPlace + viewHeight) / rowHeight) + EXTRA_ROWS)
  const above = Math.max(0, place - (rowsPlace - first * rowHeight))
  return {
    listRef,
    onScroll: () => setScrollTop(listRef.current?.scrollTop ?? 0),
    first,
    last,
    above,
    below: Math.max(0, height - above - (last - first) * rowHeight),
    // For a row of the rows shown now, or of the ones shown next.
    scrollToRow: (row: number, isInNextRows: boolean) => {
      if (isInNextRows) pendingRow.current = row
      else scrollTo(row)
    },
  }
}
