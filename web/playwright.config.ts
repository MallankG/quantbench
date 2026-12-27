import { defineConfig, devices } from '@playwright/test'

// E2E_URL tests a deployed site instead of a local build with the mock server.
// CHROMIUM names a Chromium that is already installed, if Playwright's own is not.
const url = process.env.E2E_URL
export default defineConfig({
  testDir: 'tests/e2e',
  workers: 2,
  use: { baseURL: url ?? 'http://localhost:4173', trace: 'off', launchOptions: { executablePath: process.env.CHROMIUM || undefined } },
  projects: [
    { name: 'computer', use: { ...devices['Desktop Chrome'], viewport: { width: 1440, height: 900 } } },
    { name: 'phone', use: { ...devices['Pixel 7'] } },
    { name: 'small phone', use: { ...devices['Pixel 7'], viewport: { width: 360, height: 640 } }, grep: /fits/ },
  ],
  webServer: url ? undefined : { command: 'npm run build && npm run preview', env: { MOCK: '1' }, url: 'http://localhost:4173', timeout: 90_000 },
})
