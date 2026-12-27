// localStorage may be switched off. Then a choice only lasts for this visit.
export function recall(key: string): string | null {
  try { return localStorage.getItem(key) } catch { return null }
}
export function remember(key: string, value: string) {
  try { localStorage.setItem(key, value) } catch { /* only for this visit then */ }
}
