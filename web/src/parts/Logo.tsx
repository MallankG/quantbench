// A line of blocks on a bench: the packed columns of the database. One is amber.
export function Logo({ className }: { className?: string }) {
  return (
    <svg viewBox="0 0 32 32" className={className} aria-hidden="true">
      <rect width="32" height="32" rx="7" fill="#00695e" />
      <path d="M7 7h4v12H7zM13 11h4v8h-4z" fill="#c9ebe5" />
      <path d="M19 5h4v14h-4z" fill="#ffb726" />
      <path d="M5 22h22v2.5H5z" fill="#fff" />
    </svg>
  )
}
