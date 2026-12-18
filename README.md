# Sputy9

**Sputy9** es una **radio personal que puedes poner online tú mismo** y una **semicopia privada de Spotify**: reproduce toda tu música local o **descarga canciones directamente desde YouTube** a tu ordenador, sin anuncios y sin suscripciones.

---

## ¿Qué incluye?

### 1. Sputy9 — Tu Spotify Privado y Control Móvil (PWA)
- **Música local + descarga directa desde YouTube**: busca cualquier canción en tu disco duro o descárgala directo desde YouTube (por ID exacto) y agrégala a tu biblioteca al instante.
- **Sin anuncios y 0 gasto de tokens de IA** en el reproductor personal.
- **Multicuenta con PIN independiente**: crea perfiles separados para amigos o familia (cada cuenta con sus propias listas, sin acceso a la cabina de radio).
- **Listas compartidas (`🤝`)**: comparte tus listas con todos los usuarios o solo con los que elijas, y cópialas a tu perfil para agregar o quitar canciones libremente.
- **Modo Sin Internet (Offline)**: guarda listas enteras en tu móvil para escucharlas incluso con el PC apagado o sin conexión, con cambio automático de canción con la pantalla bloqueada.
- **Buscador rápido + Estadísticas (`📊`)**: sube automáticamente al principio las canciones con más de 5 reproducciones (`🔥 Nx`), muestra las más sonadas, descargas recientes y limpia duplicados.

### 2. Cabina de Radio Online 24/7 (`DiscNativePro`, C++20 / JUCE 8)
- Mezclador DJ de escritorio con doble deck, AutoMix y emisión OGG/Vorbis en vivo con **Icecast2** y **Cloudflare Tunnel** (sin abrir puertos en el router).
- Asistente opcional **AI DJ (Google Gemini)** para programar bloques y locuciones gratuitas en español con voz neuronal (**Piper TTS**).

---

## Instalación rápida (Windows 64-bit)
Descarga **`Sputy9_RadioPatiperro_Instalador_x64.zip`** desde la sección **Releases** de este repositorio, descomprímelo y ejecuta `INSTALAR.bat`.

> **Privacidad**: este repositorio no incluye API keys, PINs ni dominios personales. Cada usuario configura su propio PIN y (opcionalmente) su propio dominio en Cloudflare Tunnel.
