html_web: the cpp_html browser engine compiled to WebAssembly, with its server
==============================================================================

This folder is all a server needs. It runs with Node.js 20 or later and nothing else (no npm install):
everything was built beforehand on the development machine and the folder is copied as is. It holds no native
binaries, only plain .mjs files that use Node's built-in modules and the prebuilt html_web.{js,wasm,data} (with .gz
copies), so it needs no build step, no npm install and no download here, and runs unchanged on Linux (x64 and arm64)
and macOS.

    node server.mjs                      # http://127.0.0.1:8000/ on this machine only
    node server.mjs --help               # every option

Open the printed address in Chrome, Edge or Firefox. The page is the browser: type an address in its bar. html_web
loads sites with its own network stack (curl and mbedTLS inside html_web.wasm); its TCP connections go through
server.mjs (Emscripten's websocket_to_posix_proxy protocol on the same port), so every connection is made from the
machine that runs server.mjs.

Files
-----
  index.html                 the page (html_web's shell)
  html_web.js, .wasm, .data  the module; html_web.data holds fonts and the CA certificates for https
  *.gz                       precompressed copies, served when the browser accepts gzip (keep their times: rsync -a,
                             scp -rp)
  server.mjs                 the server and socket proxy; websocket.mjs, socket_proxy.mjs and egress.mjs are its parts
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
  * HTTPS: browsers give the page SharedArrayBuffer (which html_web needs) only in a secure context, which on anything
    but localhost means HTTPS. --cert and --key serve HTTPS, and the WebSocket as wss on the same port.
  * Host names: requests must name this server: localhost, an IP address, or a name given with --allowed-host. This
    stops DNS rebinding.
  * Every WebSocket must carry this run's random token (the page gets it from the / redirect) and come from a page of
    this server (Origin: the same scheme, host and port).
  * Egress filter, always on: connections only to ports 80 and 443 (--allow-ports 80,443,8080 or all to change), and
    never to loopback, private (10/8, 172.16/12, 192.168/16, fc00::/7), link-local (169.254/16 with the cloud metadata
    address 169.254.169.254, fe80::/10), CGNAT (100.64/10), multicast, unspecified, reserved or documentation
    addresses, nor IPv4-mapped, NAT64 or 6to4 forms of them, unless --allow-private is given. The check is made on
    the address actually connected to, after the page's DNS lookup, so DNS rebinding cannot get around it.
  * Limits: 32 connections at once per client address (IPv6: per /64); 64 sockets per page session, 128 per client
    address, 1024 in all; 8 sessions per client address, 64 in all (at a limit, a session idle for 60 s makes room);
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
