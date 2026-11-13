import { createRoot } from 'react-dom/client';
import { BrowserRouter } from 'react-router';
import App from './App.jsx';
import './styles.css';

createRoot(document.getElementById('app')).render(<BrowserRouter><App /></BrowserRouter>);
if (location.search.includes('selftest')) import('./selftest.js').then((m) => m.runSelfTest());
