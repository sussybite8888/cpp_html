import { lazy, Suspense, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { createPortal } from 'react-dom';
import { NavLink, Route, Routes } from 'react-router';

const LazyChart = lazy(() => import('./LazyChart.jsx'));

function Home() {
  const [count, setCount] = useState(0);
  const [text, setText] = useState('');
  const [log, setLog] = useState([]);
  const [measure, setMeasure] = useState('');
  const boxRef = useRef(null);
  useEffect(() => {
    const add = (s) => setLog((l) => [...l, s]);
    add('mounted');
    Promise.resolve().then(() => add('micro'));
    const t = setTimeout(() => add('timeout'), 20);
    const raf = requestAnimationFrame(() => add('raf'));
    return () => { clearTimeout(t); cancelAnimationFrame(raf); };
  }, []);
  useLayoutEffect(() => {
    const r = boxRef.current.getBoundingClientRect();
    setMeasure(`w=${r.width} h=${r.height}`);
  }, []);
  const portalRoot = document.getElementById('portal-root');
  return (
    <main id="home-page">
      <div className="strip">
        <button id="counter" onClick={() => setCount((c) => c + 1)}>Clicks: <b id="count-val">{count}</b></button>
        <input id="text" type="text" value={text} placeholder="type here" onChange={(e) => setText(e.target.value)} />
      </div>
      <section className="card"><h2>Counter</h2><p>Count is <b>{count}</b> (button is in the fixed strip).</p></section>
      <section className="card"><h2>Controlled input</h2>
        <p>You typed: <span id="echo">{text}</span> (<span id="echo-len">{text.length}</span> chars)</p></section>
      <section className="card"><h2>Effects</h2><p id="effects-log">{log.join(',')}</p></section>
      <section className="card"><h2>Layout</h2>
        <div id="measure-box" className="measure" ref={boxRef} /><p id="measure-out">{measure}</p></section>
      {portalRoot && createPortal(<div id="portal-content" className="portal">Portal says hi</div>, portalRoot)}
    </main>
  );
}

function Todos() {
  const [items, setItems] = useState([]);
  const [draft, setDraft] = useState('');
  const [filter, setFilter] = useState('');
  const next = useRef(1);
  const add = () => { if (!draft) return; setItems([...items, { id: next.current++, text: draft }]); setDraft(''); };
  const up = (i) => { if (i === 0) return; const c = [...items]; [c[i - 1], c[i]] = [c[i], c[i - 1]]; setItems(c); };
  const shown = items.filter((t) => t.text.includes(filter));
  return (
    <main id="todos-page">
      <section className="card wide"><h2>Todos</h2>
        <input id="todo-input" type="text" value={draft} placeholder="new todo" onChange={(e) => setDraft(e.target.value)} />{' '}
        <button id="todo-add" onClick={add}>Add</button>{' '}
        <input id="todo-filter" type="text" value={filter} placeholder="filter" onChange={(e) => setFilter(e.target.value)} />
        <ul id="todo-list" className="todos">
          {shown.map((t) => (
            <li key={t.id} data-text={t.text}><span className="t">{t.text}</span>
              <button className="up" onClick={() => up(items.indexOf(t))}>Up</button>
              <button className="rm" onClick={() => setItems(items.filter((x) => x !== t))}>Remove</button></li>
          ))}
        </ul></section>
    </main>
  );
}

function DataPage() {
  const [out, setOut] = useState('loading');
  const [showLazy, setShowLazy] = useState(false);
  const [ro, setRo] = useState('unsupported');
  const [width, setWidth] = useState(300);
  const [reveal, setReveal] = useState(typeof IntersectionObserver === 'undefined' ? 'unsupported' : 'waiting');
  const roRef = useRef(null);
  const revRef = useRef(null);
  useEffect(() => {
    fetch('/data/hello.json').then((r) => r.json()).then((d) => setOut(`${d.message}: ${d.items.join(',')}`)).catch((e) => setOut('error ' + e));
  }, []);
  useEffect(() => {
    if (typeof ResizeObserver === 'undefined') return;
    const o = new ResizeObserver((es) => { const r = es[0].contentRect; setRo(`size=${Math.round(r.width + 4)}x${Math.round(r.height + 4)}`); });
    o.observe(roRef.current);
    return () => o.disconnect();
  }, []);
  useEffect(() => {
    if (typeof IntersectionObserver === 'undefined') return;
    const o = new IntersectionObserver((es) => { if (es.some((e) => e.isIntersecting)) setReveal('visible'); });
    o.observe(revRef.current);
    return () => o.disconnect();
  }, []);
  return (
    <main id="data-page">
      <section className="card"><h2>Fetch</h2><p id="fetch-out">{out}</p></section>
      <section className="card"><h2>Code splitting</h2>
        <button id="lazy-btn" onClick={() => setShowLazy(true)}>Load chart</button>
        {showLazy && <Suspense fallback={<p>loading chunk</p>}><LazyChart /></Suspense>}</section>
      <section className="card wide"><h2>ResizeObserver</h2>
        <div id="ro-box" className="robox" ref={roRef} style={{ width }} />
        <p><span id="ro-out">{ro}</span> <button id="ro-grow" onClick={() => setWidth(400)}>Grow</button></p></section>
      <section id="reveal" className="reveal" ref={revRef} data-state={reveal}>Lazily revealed section ({reveal})</section>
    </main>
  );
}

export default function App() {
  return (
    <>
      <header className="site"><h1>React test app</h1>
        <nav>
          <NavLink to="/" end data-nav="home">Home</NavLink>
          <NavLink to="/todos" data-nav="todos">Todos</NavLink>
          <NavLink to="/data" data-nav="data">Data</NavLink>
        </nav></header>
      <Routes>
        <Route path="/" element={<Home />} />
        <Route path="/todos" element={<Todos />} />
        <Route path="/data" element={<DataPage />} />
      </Routes>
    </>
  );
}
