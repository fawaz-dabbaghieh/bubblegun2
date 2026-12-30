import { useEffect, useState } from 'react'

const LINKS = [
  { href: 'https://github.com/fawaz-dabbaghieh/bubblegun2', label: 'BubbleGun2' },
  { href: 'https://fawaz-dabbaghieh.github.io/gfaidx-viz/', label: 'gfaidx-viz' },
]

function startsDark(): boolean {
  const saved = localStorage.getItem('theme')
  return saved ? saved === 'dark' : window.matchMedia('(prefers-color-scheme: dark)').matches
}

export function Header({ onHome }: { onHome: (() => void) | null }) {
  const [isDark, setIsDark] = useState(startsDark)
  useEffect(() => {
    document.documentElement.dataset.theme = isDark ? 'dark' : 'light'
  }, [isDark])

  const switchTheme = () => {
    localStorage.setItem('theme', isDark ? 'light' : 'dark')
    setIsDark(!isDark)
  }
  const switchLabel = isDark ? 'Switch to light mode' : 'Switch to dark mode'
  return (
    <header className="app-header">
      <h1>BubbleGun2</h1>
      {onHome && (
        <button type="button" className="button" onClick={onHome}>
          Open another graph
        </button>
      )}
      <nav aria-label="Project links">
        {LINKS.map(({ href, label }) => (
          <a key={href} href={href} target="_blank" rel="noopener noreferrer">
            {label}
          </a>
        ))}
        <button type="button" className="theme-toggle" onClick={switchTheme} title={switchLabel} aria-label={switchLabel}>
          <svg viewBox="0 0 16 16" width="18" height="18" aria-hidden="true">
            {isDark ? (
              <>
                <circle cx="8" cy="8" r="3" />
                <path d="M8 1v1.6M8 13.4V15M1 8h1.6M13.4 8H15M3.05 3.05l1.13 1.13M11.82 11.82l1.13 1.13M3.05 12.95l1.13-1.13M11.82 4.18l1.13-1.13" />
              </>
            ) : (
              <path d="M13.5 9.6A5.75 5.75 0 0 1 6.4 2.5a5.75 5.75 0 1 0 7.1 7.1Z" />
            )}
          </svg>
        </button>
      </nav>
    </header>
  )
}
