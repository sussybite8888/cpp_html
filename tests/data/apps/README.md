# Framework test apps

Small React 19 (Vite + react-router), Vue 3 (Vite + vue-router) and Next.js 16 (app router, static export) sites used to
test cpp_html against real framework code. Built output is committed so the runner works offline.

Rebuild one app (needs network or a warm npm cache):

    cd tests/data/apps/<react|vue|next> && npm ci && npm run build   # -> dist/ (react, vue) or out/ (next)
    rm -rf node_modules .next

`shared/selftest.js` is the framework-independent self-test driver; each app holds a copy (react/src/selftest.js,
vue/src/selftest.js, next/app/selftest-driver.js). Edit the shared one, copy it, rebuild.

Run in our engine and in Chrome (needs Node 22+ and Chrome):

    python3 tools/run_apps.py [--app react|vue|next] [--engine ours|chrome|both] [--out DIR] [--strict]

Each app answers `?selftest` by running 12 named checks and publishing `window.__appTest`. The runner also takes a
screenshot and replays a real-input scenario (click the counter, type "hello") through `--input`. These are not ctests.
