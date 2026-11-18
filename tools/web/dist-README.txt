html_web: the cpp_html browser engine compiled to WebAssembly, with its server
==============================================================================

This folder is all a server needs. It runs with Node.js 20 or later and nothing else (no npm install):
everything was built beforehand on the development machine and the folder is copied as is. It holds no native
binaries, only plain .mjs files that use Node's built-in modules and the prebuilt html_web.{js,wasm,data} and
html_web_st.{js,wasm} (with .gz copies), so it needs no build step, no npm install and no download here, and runs
unchanged on Linux (x64 and arm64) and macOS.

    node server.mjs                      # http://127.0.0.1:8000/ on this machine only
    node server.mjs --help               # every option

Open the printed address in Chrome, Edge or Firefox. The page is the browser: type an address in its bar. html_web
loads sites with its own network stack (curl and mbedTLS inside the .wasm); its TCP connections go through server.mjs
(over a WebSocket on the same port), so every connection is made from the machine that runs server.mjs.

Two builds, one page
--------------------
  * html_web (threaded, faster): its network and image decoding run on Web Workers that share memory with the page,
    which needs SharedArrayBuffer. Browsers allow that only on a cross-origin isolated page, and the
    Cross-Origin-Opener-Policy / Cross-Origin-Embedder-Policy headers server.mjs sends isolate a page only in a secure
    context: HTTPS, or http://localhost (127.0.0.1) on the same machine.
  * html_web_st (single-threaded): the same engine without threads, for every other case, mainly plain HTTP from
    another machine (http://203.0.113.5:8000/, http://browser.example.com/). Its network runs on the page's main
    thread between frames through the server's relay (/relay), so pages load more slowly (more so on heavy sites), but
    it needs nothing from the browser beyond WebAssembly and WebSockets.
The page picks by itself (the small label next to the network dot in its bar says which one runs; hover it for why).
Both use html_web.data, so the fonts and certificates are shipped once.

Files
-----
  index.html                 the page (html_web's shell; it loads one of the two builds)
  html_web.js, .wasm, .data  the threaded module; html_web.data holds fonts and the CA certificates for https
  html_web_st.js, .wasm      the single-threaded module (it loads html_web.data too)
  *.gz                       precompressed copies, served when the browser accepts gzip (keep their times: rsync -a,
                             scp -rp)
  server.mjs                 the server, socket proxy and relay; websocket.mjs, socket_proxy.mjs, relay.mjs and
                             egress.mjs are its parts
  licenses/                  licences of the fonts and of the code inside html_web.wasm (licenses/FONTS.txt lists the
                             fonts, their versions and sources)

Deploying on a server
---------------------
The socket proxy makes TCP connections from your server for whoever uses the page, so the server is safe by default:

  * It listens on 127.0.0.1 only. Another address must be asked for (--host) and then needs either an access key or an
    explicit --public:

        export CPP_HTML_ACCESS_KEY='a long random secret'      # or --access-key-file FILE (avoid --access-key KEY:
        node server.mjs --host 0.0.0.0 --port 443 \          #  command lines are visible to other users)
             --cert /etc/letsencrypt/live/example.com/fullchain.pem --key /etc/letsencrypt/live/example.com/privkey.pem \
             --allowed-host example.com

    The page asks for the key once (a cookie keeps it for 30 days); every file and the WebSocket check it. --public
    serves anyone without a key and prints a warning.
  * HTTPS: browsers give the page SharedArrayBuffer (which the threaded build needs) only in a secure context, which
    on anything but localhost means HTTPS. --cert and --key serve HTTPS, and the WebSocket as wss on the same port.
  * Plain HTTP works too (the page then runs html_web_st, see "Two builds, one page"):

        export CPP_HTML_ACCESS_KEY='a long random secret'
        node server.mjs --host 0.0.0.0 --port 8000 --allowed-host browser.example.com    # http://browser.example.com:8000/
        node server.mjs --host 0.0.0.0 --port 8000                                       # http://203.0.113.5:8000/ (an IP)

    What plain HTTP exposes: anyone on the network path between a visitor and the server (the same Wi-Fi, an ISP, a
    proxy) can read the access key when it is typed in, the login cookie and the session token, and with them use the
    server's relay as that visitor could; they also see which sites are opened (the destination names travel in the
    clear) and the plain-http sites' contents. html_web's own TLS keeps https sites' contents encrypted between the
    page and the site, but only against eavesdroppers: anyone who can modify the traffic (a hostile Wi-Fi or proxy)
    can replace index.html, the .js or the .wasm on the way, and a replaced engine sees everything browsed and typed
    in html_web, https sites and passwords included. So do not use plain HTTP on untrusted networks or for logins.
    server.mjs prints a warning when it serves other machines without TLS. Prefer HTTPS where you can (also a TLS
    reverse proxy, below).
  * Host names: requests must name this server: localhost, an IP address, or a name given with --allowed-host. This
    stops DNS rebinding.
  * Every WebSocket must carry this run's random token (the page gets it from the / redirect) and come from a page of
    this server (Origin: the same scheme, host and port).
  * Egress filter, always on: connections only to ports 80 and 443 (--allow-ports 80,443,8080 or all to change), and
    never to loopback, private (10/8, 172.16/12, 192.168/16, fc00::/7), link-local (169.254/16 with the cloud metadata
    address 169.254.169.254, fe80::/10), CGNAT (100.64/10), multicast, unspecified, reserved or documentation
    addresses, nor IPv4-mapped, NAT64 or 6to4 forms of them, unless --allow-private is given. The check is made on
    the address actually connected to (for the relay: every address the server's own DNS lookup returned), so DNS
    rebinding cannot get around it.
  * Limits (the proxy and the relay alike): 32 connections at once per client address (IPv6: per /64); 64 sockets per
    page session, 128 per client address, 1024 in all; 8 sessions per client address, 64 in all (at a limit, a session idle for 60 s makes room);
    4 MB per message; connections idle for 300 s are closed; connects give up after 30 s (all can be changed:
    --help). Clients or sites that stop reading are paused, not buffered without end.

Behind a reverse proxy
----------------------
Keep server.mjs on 127.0.0.1 and let the proxy terminate TLS. Pass the WebSocket upgrade through, keep the Host header
(with its port), keep the Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy headers server.mjs sends, and
start server.mjs with --trust-proxy (client addresses from X-Forwarded-For, the scheme from X-Forwarded-Proto), an
access key (or --public) and the public name. Without --trust-proxy and an access key, server.mjs refuses requests a
proxy forwards (403; the log says why). With --trust-proxy, server.mjs sees only the proxy's connections, so limit
connections per client in the proxy (nginx: limit_conn below):

    CPP_HTML_ACCESS_KEY=... node server.mjs --port 8000 --trust-proxy --allowed-host browser.example.com

nginx:

    server {
      listen 443 ssl;
      server_name browser.example.com;
      ssl_certificate     /etc/letsencrypt/live/browser.example.com/fullchain.pem;
      ssl_certificate_key /etc/letsencrypt/live/browser.example.com/privkey.pem;
      client_max_body_size 16k;
      limit_conn perip 32;                                  # http { limit_conn_zone $binary_remote_addr zone=perip:10m; }
      location / {
        proxy_pass http://127.0.0.1:8000;
        proxy_http_version 1.1;
        proxy_set_header Upgrade $http_upgrade;
        proxy_set_header Connection $connection_upgrade;   # map $http_upgrade $connection_upgrade {default upgrade; '' close;}
        proxy_set_header Host $http_host;
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto $scheme;
        proxy_read_timeout 1h;                              # the page's WebSocket stays open while it is used
        proxy_buffering off;
      }
    }

Caddy (headers and the upgrade pass through by default):

    browser.example.com {
      reverse_proxy 127.0.0.1:8000
    }

Running it as a service: a systemd unit with User= set to an unprivileged account, Environment=CPP_HTML_ACCESS_KEY=...
(or EnvironmentFile=), WorkingDirectory= this folder and ExecStart=/usr/bin/node server.mjs --port 8000 --trust-proxy
--allowed-host browser.example.com. To listen on port 443 directly, give node the capability instead of running it as
root (setcap cap_net_bind_service=+ep $(command -v node)), or use the reverse proxy.

What the server does not do
---------------------------
It is not an anonymising proxy and keeps no logs of addresses visited beyond one line per refused connection and per
session (counts only). Sites see the server's address. Connections are plain TCP: html_web does TLS itself, so https
sites are end-to-end encrypted between the page and the site, and the server sees only the destination address.
