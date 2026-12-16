// Tiny static file server for the Web tests.
//
// Serves a scratch copy of the built site on an ephemeral loopback port so a run
// never collides with another worker, never needs a fixed origin and never
// touches docs/app (the built .js/.wasm/.data are gitignored CI artifacts).
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.wasm': 'application/wasm',
  '.data': 'application/octet-stream',
  '.dez': 'application/json; charset=utf-8',
  '.dezpart': 'application/json; charset=utf-8',
  '.png': 'image/png',
  '.svg': 'image/svg+xml',
  '.css': 'text/css; charset=utf-8',
  '.txt': 'text/plain; charset=utf-8',
};

export async function serveDirectory(root, { host = '127.0.0.1' } = {}) {
  // Windows Node normalizes joined paths (including UNC roots) to backslashes.
  root = path.resolve(root);
  const server = http.createServer((request, response) => {
    const url = new URL(request.url, `http://${host}`);
    let pathname = decodeURIComponent(url.pathname);
    if (pathname.endsWith('/')) pathname += 'index.html';
    const file = path.join(root, path.normalize(pathname).replace(/^(\.\.[/\\])+/, ''));
    if (!file.startsWith(root)) {
      response.writeHead(403).end('outside the served root');
      return;
    }
    fs.readFile(file, (error, data) => {
      if (error) {
        response.writeHead(404, { 'content-type': 'text/plain' }).end(`not found: ${pathname}`);
        return;
      }
      response.writeHead(200, {
        'content-type': MIME[path.extname(file).toLowerCase()] || 'application/octet-stream',
        'cache-control': 'no-store',
        // The loader is loaded same-origin; no COOP/COEP is needed, but allow
        // IndexedDB and crypto.subtle to behave like production (localhost is a
        // secure context, so SubtleCrypto is available and the digest is SHA-256).
        'content-length': data.length,
      });
      response.end(data);
    });
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, host, resolve);
  });
  const { port } = server.address();
  return {
    port,
    origin: `http://${host}:${port}`,
    close: () =>
      new Promise((resolve) => {
        server.close(() => resolve());
      }),
  };
}
