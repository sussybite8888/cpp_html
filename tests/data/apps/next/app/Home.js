'use client';
import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { createPortal } from 'react-dom';
import s from './site.module.css';

export default function Home() {
  const [count, setCount] = useState(0);
  const [text, setText] = useState('');
  const [log, setLog] = useState([]);
  const [measure, setMeasure] = useState('');
  const [portalRoot, setPortalRoot] = useState(null);
  const boxRef = useRef(null);
  useEffect(() => {
    const add = (x) => setLog((l) => [...l, x]);
    add('mounted');
    setPortalRoot(document.getElementById('portal-root'));
    Promise.resolve().then(() => add('micro'));
    const t = setTimeout(() => add('timeout'), 20);
    const raf = requestAnimationFrame(() => add('raf'));
    return () => { clearTimeout(t); cancelAnimationFrame(raf); };
  }, []);
  useLayoutEffect(() => {
    const r = boxRef.current.getBoundingClientRect();
    setMeasure(`w=${r.width} h=${r.height}`);
  }, []);
  return (
    <main id="home-page" className={s.page}>
      <div className={s.strip}>
        <button id="counter" onClick={() => setCount((c) => c + 1)}>Clicks: <b id="count-val">{count}</b></button>
        <input id="text" type="text" value={text} placeholder="type here" onChange={(e) => setText(e.target.value)} />
      </div>
      <section className={s.card}><h2>Counter</h2><p>Count is <b>{count}</b> (button is in the fixed strip).</p></section>
      <section className={s.card}><h2>Controlled input</h2>
        <p>You typed: <span id="echo">{text}</span> (<span id="echo-len">{text.length}</span> chars)</p></section>
      <section className={s.card}><h2>Effects</h2><p id="effects-log">{log.join(',')}</p></section>
      <section className={s.card}><h2>Layout</h2>
        <div id="measure-box" className={s.measure} ref={boxRef} /><p id="measure-out">{measure}</p></section>
      {portalRoot && createPortal(<div id="portal-content" className={s.portal}>Portal says hi</div>, portalRoot)}
    </main>
  );
}
