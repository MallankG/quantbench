import { describe, expect, it } from 'vitest'
import { boardAt, jobCount, lengthOfRun, momentsOf, type Run } from '@/lib/cluster'
import recording from '../../src/recorded/cluster.json'

const run = recording as unknown as Run
// Two workers, two stocks, two settings. B dies with two jobs.
const small: Run = {
  recorded: '2026-01-01', commit: 'x', stocks: ['ACME', 'BOLT'], settings: 2, workers: ['A', 'B'], lease_ms: 5000, one: 'f', many: 'f',
  steps: [[0, 'started', '', -1], [10, 'joined', 'A', -1], [10, 'borrowed', 'A', 0], [20, 'joined', 'B', -1], [20, 'borrowed', 'B', 2], [20, 'borrowed', 'B', 3],
    [30, 'finished', 'A', 0], [30, 'borrowed', 'A', 1], [40, 'killed', 'B', -1], [50, 'finished', 'A', 1], [50, 'copied', 'A', 2],
    [5020, 'lost', 'B', -1], [5030, 'finished', 'A', 2], [5030, 'borrowed', 'A', 3], [6000, 'finished', 'A', 3], [6000, 'ended', '', -1]],
}

describe('the recorded run over several workers', () => {
  it('knows who has what at each moment', () => {
    expect(boardAt(small, 0).jobs.every((j) => j.state === 'waiting')).toBe(true)
    expect(boardAt(small, 45)).toMatchObject({ done: 1, workers: { A: { mood: 'working', done: 1, stock: 'ACME' }, B: { mood: 'silent', stock: 'BOLT' } } })
    expect(boardAt(small, 60).jobs[2]).toEqual({ state: 'lent', by: ['B', 'A'] })
    // The dead worker's jobs go back, but not the one that somebody else has too.
    expect(boardAt(small, 5025).jobs.slice(2)).toEqual([{ state: 'lent', by: ['A'] }, { state: 'waiting', by: [] }])
    expect(boardAt(small, 6000)).toMatchObject({ done: 4, workers: { A: { mood: 'home', done: 4 }, B: { mood: 'lost', done: 0 } } })
  })
  it('tells it in the order in which it happened', () => {
    expect(momentsOf(small).map((m) => m.title)).toEqual(['The workers join', 'Worker B is killed', 'The first copy', 'Worker B counts as dead', 'All 4 jobs have one answer'])
    expect(momentsOf(small)[1].text).toContain('takes 2 unfinished jobs')
    expect(momentsOf(small)[2].text).toContain('that B still has')
  })
  it('is complete: every job is finished once, although a worker died', () => {
    const finished = run.steps.filter((s) => s[1] === 'finished').map((s) => s[3])
    expect(finished.length).toBe(jobCount(run))
    expect(new Set(finished).size).toBe(jobCount(run))
    expect(run.steps.filter((s) => s[1] === 'lost').length).toBe(1)
    expect(boardAt(run, lengthOfRun(run)).done).toBe(jobCount(run))
    expect(run.many).toBe(run.one)
    expect(run.steps.every((s, i) => i === 0 || s[0] >= run.steps[i - 1][0])).toBe(true)
  })
})
