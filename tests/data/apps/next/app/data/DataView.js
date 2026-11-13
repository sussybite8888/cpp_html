'use client';
import dynamic from 'next/dynamic';
import { useEffect, useRef, useState } from 'react';
import s from '../site.module.css';

const LazyChart = dynamic(() => import('./LazyChart'), { loading: () => <p>loading chunk</p> });

export default function DataView() {
  const [out, setOut] = useState('loading');
  const [showLazy, setShowLazy] = useState(false);
  const [ro, setRo] = useState('unsupported');
  const [width, setWidth] = useState(300);
  const [reveal, setReveal] = useState('waiting');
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
    if (typeof IntersectionObserver === 'undefined') { setReveal('unsupported'); return; }
    const o = new IntersectionObserver((es) => { if (es.some((e) => e.isIntersecting)) setReveal('visible'); });
    o.observe(revRef.current);
    return () => o.disconnect();
  }, []);
  return (
    <main id="data-page" className={s.page}>
      <section className={s.card}><h2>Fetch</h2><p id="fetch-out">{out}</p></section>
      <section className={s.card}><h2>Code splitting</h2>
        <button id="lazy-btn" onClick={() => setShowLazy(true)}>Load chart</button>
        {showLazy && <LazyChart />}</section>
      <section className={`${s.card} ${s.wide}`}><h2>ResizeObserver</h2>
        <div id="ro-box" className={s.robox} ref={roRef} style={{ width }} />
        <p><span id="ro-out">{ro}</span> <button id="ro-grow" onClick={() => setWidth(400)}>Grow</button></p></section>
      <section id="reveal" className={s.reveal} ref={revRef} data-state={reveal}>Lazily revealed section ({reveal})</section>
    </main>
  );
}
