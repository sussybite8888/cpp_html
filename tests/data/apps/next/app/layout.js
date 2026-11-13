import './globals.css';
import Nav from './Nav';
import SelfTest from './SelfTest';

export const metadata = { title: 'Next test app' };

export default function RootLayout({ children }) {
  return (
    <html lang="en">
      <body>
        <div id="app"><Nav />{children}</div>
        <div id="portal-root"></div>
        <SelfTest />
      </body>
    </html>
  );
}
