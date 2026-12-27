import type { PartId } from './system'

// Where the parts of the diagram stand, and how the wires run between them.
// Everything is in real pixels, so that the text never shrinks with the page.
// `below`: on a wide page there is room under a part to show what it does.
export interface Box { x: number; y: number; w: number; h: number }
type Point = [number, number]
export interface Layout { height: number; boxes: Record<PartId, Box>; route: (from: PartId, to: PartId) => Point[]; below?: (id: PartId) => Box }

const midX = (b: Box) => b.x + b.w / 2
const midY = (b: Box) => b.y + b.h / 2
const right = (b: Box) => b.x + b.w
const under = (b: Box) => b.y + b.h

function wide(width: number): Layout {
  const w = Math.min(176, (width - 4 * 44) / 5)
  const h = 72
  const gap = (width - 5 * w) / 4
  const at = (col: number, row: number): Box => ({ x: col * (w + gap), y: 4 + row * 124, w, h })
  const boxes = { feed: at(0, 0), reader: at(1, 0), database: at(2, 0), query: at(3, 0), backtest: at(3, 1), options: at(3, 2), ai: at(4, 0), risk: at(4, 1) }
  const route = (from: PartId, to: PartId): Point[] => {
    const a = boxes[from]
    const b = boxes[to]
    if (from === 'ai' && to === 'backtest') {
      const x = b.x + b.w * 0.75
      const y = (under(a) + b.y) / 2
      return [[midX(a), under(a)], [midX(a), y], [x, y], [x, b.y]]
    }
    if (from === 'ai') return [[a.x, midY(a)], [right(b), midY(b)]]
    if (from === 'options') return [[midX(a), a.y], [midX(b), under(b)]]
    const x = (right(a) + b.x) / 2
    return midY(a) === midY(b) ? [[right(a), midY(a)], [b.x, midY(b)]] : [[right(a), midY(a)], [x, midY(a)], [x, midY(b)], [b.x, midY(b)]]
  }
  return { height: 4 + 2 * 124 + h + 4, boxes, route, below: (id) => ({ ...boxes[id], y: 4 + h + 26, h: 2 * 124 - 26 }) }
}

function tall(width: number): Layout {
  const gap = 36
  const w = (width - gap) / 2
  const h = 68
  const row = 104
  const at = (col: number, r: number): Box => ({ x: col * (w + gap), y: 4 + r * row, w, h })
  const boxes = { feed: at(0, 0), reader: at(1, 0), database: { ...at(0, 1), x: (width - w) / 2 }, query: at(0, 2), options: at(1, 2), ai: at(0, 3), backtest: at(1, 3), risk: at(1, 4) }
  const middle = width / 2
  const route = (from: PartId, to: PartId): Point[] => {
    const a = boxes[from]
    const b = boxes[to]
    const turn = (under(a) + b.y) / 2
    if (from === 'feed') return [[right(a), midY(a)], [b.x, midY(b)]]
    if (from === 'reader') return [[midX(a), under(a)], [midX(a), turn], [midX(b) + 24, turn], [midX(b) + 24, b.y]]
    if (from === 'database' && to === 'backtest') return [[middle, under(a)], [middle, midY(b) - 12], [b.x, midY(b) - 12]]
    if (from === 'database') {
      const x = middle + (to === 'query' ? -24 : 24)
      return [[x, under(a)], [x, turn], [midX(b), turn], [midX(b), b.y]]
    }
    if (from === 'ai' && to === 'query') return [[midX(a), a.y], [midX(b), under(b)]]
    if (from === 'ai') return [[right(a), midY(a) + 14], [b.x, midY(b) + 14]]
    return [[midX(a), under(a)], [midX(b), b.y]]
  }
  return { height: 4 + 4 * row + h + 4, boxes, route }
}

export const layoutFor = (width: number) => (width < 900 ? tall(width) : wide(width))

// A line through the points with round corners.
export function rounded(points: Point[], radius = 10) {
  let d = `M${points[0].join(' ')}`
  for (let i = 1; i < points.length - 1; i++) {
    const [p, c, n] = [points[i - 1], points[i], points[i + 1]]
    const towards = (to: Point): Point => {
      const length = Math.hypot(to[0] - c[0], to[1] - c[1])
      const r = Math.min(radius, length / 2)
      return length ? [c[0] + ((to[0] - c[0]) / length) * r, c[1] + ((to[1] - c[1]) / length) * r] : c
    }
    d += `L${towards(p).join(' ')}Q${c.join(' ')} ${towards(n).join(' ')}`
  }
  return `${d}L${points.at(-1)!.join(' ')}`
}
export const lengthOf = (points: Point[]) => points.reduce((sum, p, i) => (i ? sum + Math.abs(p[0] - points[i - 1][0]) + Math.abs(p[1] - points[i - 1][1]) : 0), 0)
