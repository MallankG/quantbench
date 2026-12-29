import { glossary } from '../glossary'
import { FlowRow } from '../parts/FlowRow'
import { Page, Section, anchor } from '../parts/Page'
import { REPO, SISTER, SISTER_REPO } from '../parts/Shell'

const out = (href: string, text: string) => <a href={href} className="font-medium text-primary underline underline-offset-4">{text}</a>

const choices: { title: string; picked: string; instead: string; cost: string }[] = [
  { title: 'Rows are kept by stock, then by time', picked: 'Most questions are about one stock.', instead: 'By time only', cost: 'Playing back the whole market has to merge all stocks again.' },
  { title: 'Small numbers instead of a general zip', picked: 'Differences and bit-packing unpack very fast.', instead: 'A tool such as zstd', cost: 'Files may be larger.' },
  { title: 'A small plan instead of full SQL', picked: 'Easy to check, so a wrong name is refused before anything runs.', instead: 'SQL', cost: 'Some questions cannot be asked.' },
  { title: 'Your place in the line instead of a guess', picked: 'The feed shows every order, so the place can be known.', instead: 'Total shares per price', cost: 'More to store and to replay.' },
  { title: 'Limits outside the AI', picked: 'A model that goes wrong cannot switch off its own brakes.', instead: 'Teaching the model the limits', cost: 'A good order is sometimes refused.' },
]

export default function AboutPage() {
  return (
    <Page title="How it works" lead="What this project is for, what is real and what is made up, and what it cannot do.">
      <Section title="The idea" text="">
        <div className="grid max-w-[70ch] gap-4 text-[17px]">
          <p>Trading firms run two kinds of software. One kind reacts to a single market event as fast as possible. The other kind looks back at millions of them and asks: what would have worked, and what is this worth? The two need opposite designs.</p>
          <p>The first kind is {out(SISTER, 'LatencyEngine')}, a small stock exchange. QuantBench is the second kind. It takes the events that such an exchange sends out, stores them, and builds the tools of a research desk on top: a database, a backtester, an options pricer and careful AI helpers.</p>
          <p>It is easy to write such tools and hard to know that they are right. So the parts are compared with papers and well-known tools wherever that is possible, and the {anchor('scores', '', 'scores')} show all results, also the ones that missed.</p>
        </div>
      </Section>

      <Section id="behind" title="What happens when you press Run">
        <FlowRow label="From a click to an answer" steps={[
          { who: 'you', name: 'You press Run', text: 'Your settings become a small message in a format called JSON.' },
          { who: 'code', name: 'The host wakes up', text: 'The C++ program sleeps when nobody is here. The first click takes a little longer.' },
          { who: 'code', name: 'The engine checks', text: 'Every name and number is checked. The server can only read, and each request has a limit.' },
          { who: 'code', name: 'The engine works', text: 'It reads the made-up day from its own database and sends back the answer.' },
        ]} />
      </Section>

      <Section id="live" title="What is live, what is recorded">
        <div className="grid gap-px overflow-hidden rounded-md border bg-border md:grid-cols-2">
          <div className="bg-card p-5"><h3 className="font-semibold">Live</h3><ul className="mt-3 list-disc space-y-1.5 pl-5 text-muted-foreground"><li>Price chart, order book and all queries</li><li>Backtests, option prices, implied volatility, hedging</li><li>The price-move model, running in C++</li></ul><p className="mt-3 text-sm text-muted-foreground">If the server does not answer, you see a recorded example with a label that says so.</p></div>
          <div className="bg-card p-5"><h3 className="font-semibold">Recorded</h3><ul className="mt-3 list-disc space-y-1.5 pl-5 text-muted-foreground"><li>All scores: they were measured before, with the scripts in the repository</li><li>The log of the research assistant</li><li>Everything that needs a language model. None runs on this site.</li></ul><p className="mt-3 text-sm text-muted-foreground">The small pictures about blocks, bits, the line and the risk gate are worked out in your browser.</p></div>
        </div>
      </Section>

      <Section id="data" title="The data" text={<>The live part uses a made-up market with twelve invented companies. LatencyEngine creates it, in the same format that Nasdaq uses. The scores about markets come from real Nasdaq days in December 2025, except where a row says "made-up". Open a row to see its data. Nasdaq offers these files as samples, but no terms were found that allow publishing them again. So neither the files nor any rows from them are on this site or in the repository. Only summary numbers are.</>} />

      <Section title="What it cannot do">
        <ul className="grid max-w-[70ch] list-disc gap-2.5 pl-5">
          <li>It does not trade. No order leaves the program.</li>
          <li>A backtest cannot show how others would have reacted to you. Past orders do not move out of your way.</li>
          <li>Eight days of data can show a careful process. They cannot prove that a strategy works.</li>
          <li>The option models assume that volatility stays the same. Real markets do not.</li>
          <li>Hidden orders are only partly visible in the feed, so real fills would differ.</li>
        </ul>
      </Section>

      <Section title="Choices, and what they cost" text="Every design gives something up. These are the ones that shaped QuantBench.">
        <ul className="grid gap-px overflow-hidden rounded-md border bg-border">
          {choices.map((c) => (
            <li key={c.title} className="grid gap-x-8 gap-y-2 bg-card px-5 py-4 md:grid-cols-[1.2fr_1fr_1fr]">
              <h3 className="font-semibold">{c.title}</h3>
              <p className="text-sm text-muted-foreground"><span className="block text-xs">Why</span><span className="text-foreground">{c.picked}</span></p>
              <p className="text-sm text-muted-foreground"><span className="block text-xs">Instead of: {c.instead.toLowerCase().replace('sql', 'SQL')}</span><span className="text-foreground">{c.cost}</span></p>
            </li>
          ))}
        </ul>
      </Section>

      <Section id="sister" title="Code and sister project">
        <div className="grid gap-px overflow-hidden rounded-md border bg-border md:grid-cols-2">
          <div className="bg-card p-5"><h3 className="font-semibold">QuantBench</h3><p className="mt-2 text-muted-foreground">C++20 for the engine, Python for training and for the language model, React for this site. </p>{REPO && <p className="mt-4">{out(REPO, 'Code on GitHub')}</p>}</div>
          <div className="bg-card p-5"><h3 className="font-semibold">LatencyEngine</h3><p className="mt-2 text-muted-foreground">A stock exchange in C++ that runs in your browser. Trade on it, lose its packets, crash it and watch it recover. QuantBench uses its message reader, order book and risk gate.</p><p className="mt-4 flex flex-wrap gap-x-6 gap-y-2">{out(SISTER, 'Open the exchange')}{out(SISTER_REPO, 'Code on GitHub')}</p></div>
        </div>
      </Section>

      <Section id="glossary" title="All terms explained" text="The same words have a dotted line under them everywhere on this site.">
        <dl className="columns-1 gap-10 md:columns-2 lg:columns-3">
          {Object.values(glossary).map(([name, meaning]) => <div key={name} className="mb-5 break-inside-avoid"><dt className="font-semibold">{name}</dt><dd className="mt-0.5 text-sm text-muted-foreground">{meaning}</dd></div>)}
        </dl>
      </Section>
    </Page>
  )
}
