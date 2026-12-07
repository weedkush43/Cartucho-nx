# Cartuchos NX

Launcher homebrew para Nintendo Switch (Atmosphère) con un carrusel de cartuchos.
Al elegir un juego, la vista pasa al borde superior de la consola, se abre la tapa del lector,
el cartucho baja vertical, hace clic y arranca el juego.

## Controles
- Izquierda / Derecha: elegir cartucho
- A: insertar y arrancar
- B: cancelar
- +: salir

## Compilar
Cada push compila solo con GitHub Actions (pestaña **Actions** → último run → artefacto `CartuchosNX`).

## Instalar
1. Copia `CartuchosNX.nro` a `sdmc:/switch/CartuchosNX/`.
2. Para que pueda arrancar juegos, ábrelo en modo aplicación: crea un forwarder (por ejemplo con sphaira)
   o mantén R al abrir un juego para entrar al hbmenu y lanzarlo desde ahí.
3. Prueba primero en emuNAND.
