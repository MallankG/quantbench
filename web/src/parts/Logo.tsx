// A line of blocks on a bench: the packed columns of the database. One is amber.
// It stands on the cover, so it needs no box of its own.
export function Logo({ className }: { className?: string }) {
  return (
    <svg viewBox="0 0 24 24" className={className} aria-hidden="true">
      <path d="M2 3h5v14H2zM9 8h5v9H9z" fill="var(--cover-soft)" />
      <path d="M16 1h5v16h-5z" fill="#ffb726" />
      <path d="M1 20h21v3H1z" fill="var(--cover-ink)" />
    </svg>
  )
}
