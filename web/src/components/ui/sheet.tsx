import * as React from "react"
import { cn } from "@/lib/utils"
import { XIcon } from "lucide-react"

// A panel that slides in from the right. The browser's own <dialog> keeps the
// focus inside, closes on Escape and gives the focus back.
function Sheet({
  open,
  onClose,
  title,
  className,
  children,
}: { open: boolean; onClose: () => void; title: string; className?: string; children: React.ReactNode }) {
  const ref = React.useRef<HTMLDialogElement>(null)
  React.useEffect(() => {
    const dialog = ref.current!
    if (open && !dialog.open) dialog.showModal()
    if (!open && dialog.open) dialog.close()
  }, [open])
  return (
    <dialog
      ref={ref}
      data-slot="sheet"
      aria-label={title}
      onClose={onClose}
      onClick={(e) => e.target === e.currentTarget && onClose()}
      className={cn("drawer border-l bg-card text-card-foreground shadow-[-16px_0_40px_-12px_rgb(0_0_0/0.35)]", className)}
    >
      {open && (
        <div className="flex h-full flex-col overflow-y-auto overscroll-contain">
          <div className="sticky top-0 z-10 flex items-center justify-between gap-4 border-b bg-card py-2 pr-2 pl-5">
            <span className="text-sm font-medium text-muted-foreground">{title}</span>
            <button type="button" onClick={onClose} aria-label="Close" className="grid size-10 place-items-center rounded-md hover:bg-accent focus-visible:outline-2 focus-visible:-outline-offset-2 focus-visible:outline-ring">
              <XIcon className="size-4" />
            </button>
          </div>
          {children}
        </div>
      )}
    </dialog>
  )
}

export { Sheet }
