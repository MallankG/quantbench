import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import tailwindcss from '@tailwindcss/vite'
import react from '@vitejs/plugin-react'
import { defineConfig } from 'vitest/config'
import { mockApi } from './tests/mock/plugin.ts'

const here = (path: string) => fileURLToPath(new URL(path, import.meta.url))

// The preview server sends the same headers as the host, so that the tests
// notice anything that the security policy would block there.
function hostHeaders(): Record<string, string> {
  try {
    const { services } = JSON.parse(readFileSync(here('../vercel.json'), 'utf8'))
    return Object.fromEntries(services.web.headers[0].headers.map((h: { key: string; value: string }) => [h.key, h.value]))
  } catch { return {} } // on the host this folder is built alone
}

// Links to the preview picture must be complete addresses. The host tells its own
// name while it builds; elsewhere the short form stays.
const fullLinks = {
  name: 'full-links',
  transformIndexHtml: (html: string) => {
    const host = process.env.VERCEL_PROJECT_PRODUCTION_URL
    return host ? html.replace('content="/og.png"', `content="https://${host}/og.png"`) : html
  },
}

export default defineConfig(({ mode }) => ({
  // `npm run dev:mock`, and MOCK=1 for the preview: a stand-in for the C++ server.
  plugins: [react(), tailwindcss(), fullLinks, mode === 'mock' || process.env.MOCK ? mockApi() : null],
  resolve: { alias: { '@': here('./src') } },
  build: { target: 'es2022', assetsInlineLimit: 0 },
  server: { proxy: mode === 'mock' ? undefined : { '/api': process.env.QB_SERVER ?? 'http://localhost:8080' } },
  preview: { headers: hostHeaders() },
  test: { include: ['tests/unit/**/*.test.{ts,tsx}'] },
}))
