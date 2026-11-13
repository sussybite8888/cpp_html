'use client';
import { useEffect } from 'react';

export default function SelfTest() {
  useEffect(() => {
    if (location.search.includes('selftest')) import('./selftest-driver.js').then((m) => m.runSelfTest());
  }, []);
  return null;
}
