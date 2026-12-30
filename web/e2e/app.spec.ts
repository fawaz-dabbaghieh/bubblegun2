import { readFileSync } from 'node:fs'
import { gzipSync } from 'node:zlib'
import { type Download, expect, type Page, test } from '@playwright/test'
import { exampleGfa } from '../src/exampleGraph'

const rows = (page: Page) => page.locator('.bubble-table tbody tr:not([aria-hidden])')
const toolbar = (page: Page) => page.locator('.table-toolbar > span')

async function openExample(page: Page) {
  await page.goto('/')
  await page.getByRole('button', { name: 'Try the example' }).click()
  await expect(page.getByRole('heading', { name: 'example.gfa' })).toBeVisible()
}

async function linesOf(download: Download) {
  return readFileSync(await download.path(), 'utf8').trimEnd().split('\n')
}

test('shows the statistics and downloads one bubble with its paths', async ({ page }) => {
  await openExample(page)
  await expect(page.getByText('8 haplotypes in 8 paths')).toBeVisible()
  await expect(page.locator('.size-column > div').first()).toBeVisible()
  await expect(page.locator('.bar-list').first()).toContainText('Superbubble')

  const waiting = page.waitForEvent('download')
  await rows(page).first().getByText('Download').click()
  const download = await waiting
  expect(download.suggestedFilename()).toMatch(/^example\.bubble_\d+\.gfa$/)
  const lines = await linesOf(download)
  expect(lines[0]).toBe('H\tVN:Z:1.1\tRS:Z:REF')
  const nodesInside = Number(await rows(page).first().locator('td').nth(5).textContent())
  expect(lines.filter(line => line.startsWith('S'))).toHaveLength(nodesInside + 2)
  expect(lines.filter(line => line.startsWith('W')).length).toBeGreaterThanOrEqual(8)
  await expect(page.getByRole('status')).toContainText('8 path pieces')
})

test('downloads a set of bubbles and the table', async ({ page }) => {
  await openExample(page)
  await rows(page).nth(0).getByRole('checkbox').check()
  await rows(page).nth(1).getByRole('checkbox').check()
  await expect(page.getByRole('status')).toContainText('2 bubbles selected')
  let waiting = page.waitForEvent('download')
  await page.getByRole('button', { name: 'Download as GFA' }).click()
  expect((await waiting).suggestedFilename()).toBe('example.2_bubbles.gfa')

  await page.getByRole('button', { name: 'Clear selection' }).click()
  const chain = page.locator('.small-table').last().locator('tbody tr').first()
  await chain.getByText('Select').click()
  await expect(page.getByRole('status')).toContainText(`${await chain.locator('td').nth(3).textContent()} bubbles selected`)

  waiting = page.waitForEvent('download')
  await page.getByRole('button', { name: 'Download this table (TSV)' }).click()
  const total = Number((await toolbar(page).textContent())!.split(' ')[0])
  expect(await linesOf(await waiting)).toHaveLength(total + 1)
})

test('filters, sorts and finds bubbles', async ({ page }) => {
  await openExample(page)
  await page.getByLabel('Type').selectOption('Superbubble')
  await expect(toolbar(page)).toContainText(/^\d+ of \d+ bubbles$/)
  for (const type of await rows(page).locator('td:nth-child(3)').allTextContents()) expect(type).toBe('Superbubble')

  await page.getByRole('button', { name: 'Clear filters' }).click()
  await expect(toolbar(page)).not.toContainText(' of ')
  await page.getByLabel('Nesting').selectOption('Nested only')
  await expect(toolbar(page)).toContainText(' of ')
  const parent = (await rows(page).first().locator('td').nth(8).textContent())!
  await rows(page).first().getByTitle('Go to this bubble').click()
  // The filter is dropped, because the outer bubble does not pass it.
  await expect(page.locator('tr.marked td').nth(1)).toHaveText(parent)
  await expect(page.locator('tr.marked')).toBeInViewport()

  // A new order starts at the top again.
  await page.getByRole('button', { name: /^ID/ }).click()
  await expect(rows(page).first().locator('td').nth(1)).toHaveText('1')

  const search = page.getByPlaceholder(/or a node/)
  await search.fill('chrDemo:1-5,000')
  await search.press('Enter')
  await expect(toolbar(page)).toContainText(' of ')
  await page.getByRole('button', { name: /^Position/ }).click()
  await expect(rows(page).first()).toContainText('chrDemo:')
  await search.fill('no-such-node')
  await search.press('Enter')
  await expect(page.getByText('No bubble holds a node “no-such-node”')).toBeVisible()
})

test('opens gzip files, also dropped ones, and explains bad ones', async ({ page }) => {
  await page.goto('/')
  await page.getByLabel('GFA file').setInputFiles({
    name: 'reads.fasta',
    mimeType: 'text/plain',
    buffer: Buffer.from('>read\nACGT\n'),
  })
  await expect(page.getByRole('alert')).toContainText('does not look like a GFA')

  const packed = gzipSync(exampleGfa())
  // Two gzip members, as from bgzip.
  const buffer = Buffer.concat([packed, gzipSync('\n')])
  await page.getByLabel('GFA file').setInputFiles({ name: 'graph.gfa.gz', mimeType: 'application/gzip', buffer })
  await expect(page.getByRole('heading', { name: 'graph.gfa.gz' })).toBeVisible()

  const data = await page.evaluateHandle(bytes => {
    const transfer = new DataTransfer()
    transfer.items.add(new File([Uint8Array.from(atob(bytes), c => c.charCodeAt(0))], 'dropped.gfa.gz'))
    return transfer
  }, buffer.toString('base64'))
  await page.dispatchEvent('body', 'dragenter', { dataTransfer: data })
  await expect(page.getByText('Drop the GFA file to open it')).toBeVisible()
  await page.dispatchEvent('body', 'drop', { dataTransfer: data })
  await expect(page.getByRole('heading', { name: 'dropped.gfa.gz' })).toBeVisible()
  await expect(page.getByText('Drop the GFA file to open it')).toBeHidden()
})

test('sends nothing anywhere', async ({ page }) => {
  const requests: string[] = []
  page.on('request', request => requests.push(`${request.method()} ${new URL(request.url()).host}`))
  await openExample(page)
  await rows(page).first().getByText('Download').click()
  await expect(page.getByRole('status')).toContainText('Saved')
  expect(new Set(requests.filter(request => request !== 'GET '))).toEqual(new Set(['GET localhost:4173']))
  // The page itself could not either.
  const sent = await page.evaluate(() =>
    fetch('https://example.org/', { method: 'POST', body: 'graph' }).then(
      () => 'sent',
      () => 'blocked',
    ),
  )
  expect(sent).toBe('blocked')
})

test('remembers the dark mode', async ({ page }) => {
  await page.goto('/')
  await page.getByRole('button', { name: 'Switch to dark mode' }).click()
  await page.reload()
  await expect(page.locator('html')).toHaveAttribute('data-theme', 'dark')
})
