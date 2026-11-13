'use client';
import { useRef, useState } from 'react';
import s from '../site.module.css';

export default function Todos() {
  const [items, setItems] = useState([]);
  const [draft, setDraft] = useState('');
  const [filter, setFilter] = useState('');
  const next = useRef(1);
  const add = () => { if (!draft) return; setItems([...items, { id: next.current++, text: draft }]); setDraft(''); };
  const up = (i) => { if (i === 0) return; const c = [...items]; [c[i - 1], c[i]] = [c[i], c[i - 1]]; setItems(c); };
  const shown = items.filter((t) => t.text.includes(filter));
  return (
    <main id="todos-page" className={s.page}>
      <section className={`${s.card} ${s.wide}`}><h2>Todos</h2>
        <input id="todo-input" type="text" value={draft} placeholder="new todo" onChange={(e) => setDraft(e.target.value)} />{' '}
        <button id="todo-add" onClick={add}>Add</button>{' '}
        <input id="todo-filter" type="text" value={filter} placeholder="filter" onChange={(e) => setFilter(e.target.value)} />
        <ul id="todo-list" className={s.todos}>
          {shown.map((t) => (
            <li key={t.id} data-text={t.text}><span className="t">{t.text}</span>
              <button className="up" onClick={() => up(items.indexOf(t))}>Up</button>
              <button className="rm" onClick={() => setItems(items.filter((x) => x !== t))}>Remove</button></li>
          ))}
        </ul></section>
    </main>
  );
}
