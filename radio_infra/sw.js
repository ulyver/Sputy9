// Service Worker for Radio Patiperro & Personal Offline Music Player
const SHELL_CACHE = 'patiperro-shell-v2';
const OFFLINE_AUDIO_CACHE = 'patiperro-offline-v1';

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches.open(SHELL_CACHE).then((cache) =>
      cache.addAll(['/', '/manifest.json', '/icon-192.png', '/icon-512.png']).catch(() => {})
    )
  );
  self.skipWaiting();
});

self.addEventListener('activate', (event) => {
  event.waitUntil(self.clients.claim());
});

self.addEventListener('fetch', (event) => {
  const url = new URL(event.request.url);

  // 1. Offline audio tracks: serve from phone cache if saved offline!
  if (url.pathname === '/api/preview') {
    const pParam = url.searchParams.get('p') || url.searchParams.get('idx') || '';
    const cacheKey = new Request('/offline-track/' + encodeURIComponent(pParam));
    event.respondWith(
      caches.open(OFFLINE_AUDIO_CACHE).then(async (cache) => {
        const cached = await cache.match(cacheKey);
        if (cached) return cached;
        return fetch(event.request);
      })
    );
    return;
  }

  // 2. App shell (/, manifest, icons): Network-first when online, Cache fallback when offline (airplane mode!)
  if (event.request.method === 'GET' && (url.pathname === '/' || url.pathname === '/index.html' || url.pathname === '/manifest.json' || url.pathname.endsWith('.png'))) {
    event.respondWith(
      fetch(event.request)
        .then((resp) => {
          if (resp && resp.ok) {
            const copy = resp.clone();
            caches.open(SHELL_CACHE).then((c) => c.put(event.request, copy)).catch(() => {});
          }
          return resp;
        })
        .catch(() => caches.match(event.request).then((m) => m || caches.match('/')))
    );
    return;
  }

  // 3. Live API calls: always network
  event.respondWith(fetch(event.request));
});
