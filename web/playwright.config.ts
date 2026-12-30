import { defineConfig, devices } from '@playwright/test'

export default defineConfig({
  testDir: 'e2e',
  workers: 2,
  use: { baseURL: 'http://localhost:4173', ...devices['Desktop Chrome'], viewport: { width: 1400, height: 1000 } },
  // The built page, as it would be on a server.
  webServer: { command: 'npm run build && npx vite preview --port 4173 --strictPort', port: 4173 },
})
