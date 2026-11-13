'use client';
import Link from 'next/link';
import { usePathname } from 'next/navigation';
import s from './site.module.css';

const LINKS = [['/', 'home', 'Home'], ['/todos/', 'todos', 'Todos'], ['/data/', 'data', 'Data']];

export default function Nav() {
  const here = usePathname();
  return (
    <header className={s.site}><h1>Next test app</h1>
      <nav>
        {LINKS.map(([href, id, label]) => (
          <Link key={id} href={href} data-nav={id} className={here === href ? s.active : ''}>{label}</Link>
        ))}
      </nav></header>
  );
}
