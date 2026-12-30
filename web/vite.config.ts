import react from '@vitejs/plugin-react'
import type { Plugin } from 'vite'
import { defineConfig } from 'vitest/config'

// The browser itself then keeps the built page from sending anything to
// another server, as the page promises.
const noUploads: Plugin = {
  name: 'no-uploads',
  apply: 'build',
  transformIndexHtml: () => [
    {
      tag: 'meta',
      attrs: {
        'http-equiv': 'Content-Security-Policy',
        content:
          "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self'; " +
          "img-src 'self' data:; worker-src 'self'; connect-src 'self'; form-action 'none'",
      },
      injectTo: 'head-prepend',
    },
  ],
}

export default defineConfig({
  plugins: [react(), noUploads],
  // Relative paths, so the built page works in any folder of a site.
  base: './',
  worker: { format: 'es' },
  test: { include: ['tests/**/*.test.ts'], testTimeout: 60_000 },
})
