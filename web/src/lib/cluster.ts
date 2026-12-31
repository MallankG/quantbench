// A recorded run over several workers, played back: who held which job at a moment?
export type Step = [ms: number, what: string, worker: string, job: number]
export interface Run {
  recorded: string; commit: string; stocks: string[]; settings: number; workers: string[]
  lease_ms: number; one: string; many: string; steps: Step[]
}
export interface Square { state: 'waiting' | 'lent' | 'done'; by: string[] }
// `silent`: dead, but the coordinator cannot know it yet.
export type Mood = 'away' | 'working' | 'silent' | 'lost' | 'home'
export interface Board { jobs: Square[]; workers: Record<string, { mood: Mood; done: number; stock: string }>; done: number }

export const jobCount = (run: Run) => run.stocks.length * run.settings
export const lengthOfRun = (run: Run) => run.steps[run.steps.length - 1][0]

export function boardAt(run: Run, ms: number): Board {
  const jobs: Square[] = Array.from({ length: jobCount(run) }, () => ({ state: 'waiting', by: [] }))
  const workers: Board['workers'] = Object.fromEntries(run.workers.map((w) => [w, { mood: 'away', done: 0, stock: '' }]))
  let done = 0
  for (const [t, what, name, job] of run.steps) {
    if (t > ms) break
    const w = workers[name]
    if (what === 'joined') w.mood = 'working'
    else if (what === 'killed') w.mood = 'silent'
    else if (what === 'lost') {
      w.mood = 'lost'
      for (const j of jobs) {
        if (j.state !== 'lent' || !j.by.includes(name)) continue
        j.by = j.by.filter((x) => x !== name)
        if (j.by.length === 0) j.state = 'waiting'
      }
    } else if (what === 'borrowed' || what === 'copied') {
      jobs[job] = { state: 'lent', by: [...jobs[job].by, name] }
      w.stock = run.stocks[Math.floor(job / run.settings)]
    } else if (what === 'finished') {
      jobs[job] = { state: 'done', by: [name] }
      w.done++
      done++
    } else if (what === 'ended') {
      for (const x of Object.values(workers)) if (x.mood === 'working') x.mood = 'home'
    }
  }
  return { jobs, workers, done }
}

export interface Moment { ms: number; title: string; text: string }
// The moments worth stopping at, in words that follow the recording.
export function momentsOf(run: Run): Moment[] {
  const first = (what: string) => run.steps.find((s) => s[1] === what)
  const seconds = (ms: number) => (ms / 1000).toFixed(1)
  const total = jobCount(run)
  const out: Moment[] = []
  const joined = run.steps.filter((s) => s[1] === 'joined')
  out.push({ ms: joined[joined.length - 1][0], title: 'The workers join', text: `${run.workers.length} workers ask for jobs. Each gets another stock, and stays with it as long as there is work, so that the data moves as little as possible.` })
  const killed = first('killed'), lost = first('lost'), copied = first('copied')
  if (killed) {
    const board = boardAt(run, killed[0])
    const held = board.jobs.filter((j) => j.state === 'lent' && j.by.includes(killed[2])).length
    out.push({ ms: killed[0], title: `Worker ${killed[2]} is killed`, text: `It takes ${held} unfinished ${held === 1 ? 'job' : 'jobs'} with it. The coordinator cannot know yet. It only notices that ${killed[2]} has stopped talking.` })
    if (lost) out.push({ ms: lost[0], title: `Worker ${lost[2]} counts as dead`, text: `${seconds(run.lease_ms)} seconds of silence are over, so its jobs go back and others may have them. What ${lost[2]} finished before stays: ${board.workers[lost[2]].done} answers are safe in the log.` })
  }
  if (copied) {
    const holder = boardAt(run, copied[0] - 1).jobs[copied[3]].by[0]
    out.push({ ms: copied[0], title: 'The first copy', text: `Nothing is left to hand out, so worker ${copied[2]} gets a copy of a job${holder ? ` that ${holder} still has` : ''}. Whoever answers first wins, and the job counts once.` })
  }
  out.push({ ms: lengthOfRun(run), title: `All ${total} jobs have one answer`, text: `One worker less, and the result is the same to the last digit: the fingerprint is ${run.many}, as in the run on one machine.` })
  return out.sort((a, b) => a.ms - b.ms)
}
