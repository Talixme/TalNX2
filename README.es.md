# TalNX2

Un plugin de [kaiHEN](https://github.com/ouncebrew/kaihen) para Switch 2 y un programa de Windows que trabaja con él. Busca y edita la memoria del juego abierto, cambia su ASM, depúralo y convierte lo que encuentres en un menú con interruptores que funciona en la consola sin el PC.

**[Descargar la última versión](https://github.com/Talixme/TalNX2/releases/latest)** · [Cheats incluidos](#cheats-incluidos) · [Instalar](#instalar) · [English](README.md)

![El menú de TalNX2 en la consola con los cheats de Tears of the Kingdom](docs/console-menu.png)

*El menú de la consola, con los cheats de Tears of the Kingdom, y sus opciones. L y R cambian de pestaña. El color de la barra sale del icono del juego. El juego se ve un poco por detrás, y con R3 pasa al otro lado de la pantalla. Dibujado en un PC con el código del propio menú, porque las capturas de la consola no incluyen los overlays.*

![La pestaña Search del programa de Windows](docs/search.png)

![Una imagen promo con el título de un juego, los nombres de sus cheats en columnas y el icono fundido con el fondo](docs/promo.jpg)

*Una imagen promo, hecha por el programa. Este juego no existe.*

- **Cheats sin el PC:** el menú descarga solo los cheats de tu juego desde esta página, si los hay. Tiene pestañas, se pone a la izquierda o a la derecha y recuerda lo que tenías encendido. Si solo hay cheats para otra versión o región de tu juego, puede probarlos, con un aviso. Mira [los juegos](#cheats-incluidos).
- **En nx2-imgui o en Ultrahand:** nuevo en la 1.13. El mismo menú se abre también desde la lista de [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay). Mira [Con Ultrahand](#con-ultrahand).
- **Funciona con NUP y con LayeredFS:** con los juegos que nx2-flow arranca directamente desde el NUP (Game loader) y con los que usan LayeredFS. También con juegos de Switch 1, incluidos los de 32 bits.
- **El helper no necesita reinicio:** ni de la consola ni del juego. Con un NUP entra en el juego que ya está abierto, y con LayeredFS ya está puesto antes de que arranque.
- **Search:** valores exactos, aproximados y desconocidos. La búsqueda se hace en la consola, así que no depende de tu red.
- **Code:** desensamblar, editar instrucciones en vivo, ver registros, poner breakpoints y encontrar qué escribe un valor.
- **Trainer:** parches, hooks y valores congelados, con interruptores y números editables. Se guardan en la SD y se usan desde el menú del plugin.
- **Cuando se actualiza el juego:** *Move To The Running Version*, en la pestaña Trainer, compara el código de las dos versiones y cambia los sitios, patrones y saltos de todos los cheats. También sirve para versiones anteriores, y dice qué cheats hay que comprobar. Necesita juegos de 64 bits, y el código de la versión para la que son los cheats, que TalNX2 guarda en tu PC cuando haces cheats con la pestaña Code.
- **Imágenes promo:** una imagen de tu trainer para compartir, con el icono del juego y los nombres de todos los cheats. Mira [Compartir tus cheats](#compartir-tus-cheats).
- **Funciona con el juego en pausa:** un cheat que enciendes con el menú HOME delante espera, y se aplica cuando el juego sigue.
- **Claude (opcional):** una extensión para Claude Desktop que usa la misma ventana por MCP. Puede buscar valores, leer código, hacer cheats e imágenes promo, sacar capturas de la pantalla de la consola, pulsar botones con un mando virtual para probar un cheat y cerrar un juego que se cuelga.

## Cheats incluidos

599 cheats para 19 juegos. Cada archivo es para la versión del juego que tiene ese build ID, y el menú muestra el ID de la que está abierta.

| Juego | Build ID | Cheats | Algunos de ellos |
| --- | --- | --- | --- |
| Bayonetta 3 (juego de Switch 1) | `B47CC79B88B7091E` | 28 | Infinite Witch Time, Infinite Magic, One-Hit Kill, Unlock All Skills |
| Donkey Kong Bananza | `E25C90C1C1366388` | 11 | Inf HP, Multi Jump, Unlock All Skills, Inf Gold |
| Elden Ring Tarnished Edition | `AE47A0F46AFA8322` | 59 | Inf HP, Movement Speed, Give All Weapons, Full Map |
| Fire Emblem: Fortune's Weave | `DB93B0125F485060` | 36 | Act Again, Always Critical, EXP Multiplier, Free Shopping And Services |
| Hyrule Warriors: Age of Imprisonment | `659CB288B5C5B2B4` | 29 | One-Hit Kill, Infinite Special, Unlock All Characters, All Materials |
| Kirby and the Forgotten Land + Star-Crossed World | `395FC326C2E5B165` | 29 | Infinite Flight, Instant Charge, Star Coins, Unlock All Abilities And Evolutions |
| Mario Kart 8 Deluxe sin actualizar (juego de Switch 1, 32 bits) | `6A85262F21B90364` | 1 | Max Speed |
| Mario Kart 8 Deluxe 4.0.1 (juego de Switch 1) | `158C0C7399AABD7B` | 1 | Max Speed |
| Mario Kart World 1.8.0 | `D00E4F399E411D06` | 20 | Choose Box Item, Infinite Items, Unlock Characters And Costumes, Multi Jump |
| Mario Kart World 1.9.0 | `F5D2AABBE31E639E` | 20 | Los mismos |
| Mario Tennis Fever | `104BCE6874603701` | 30 | Infinite Fever Shots, Unlock All Characters, Shot Power, Game Speed |
| Pokémon Pokopia | `24B7F2793553D9D2` | 38 | Give Item, Complete Pokedex, Infinite PP, All Crafting Recipes |
| Splatoon Raiders | `663C2E087A083F05` | 28 | Infinite Ink, One-Hit Kill, Rapid Fire, Unlock All Gadgets |
| Star Fox | `A7730D0F74D168D9` | 25 | God Mode, Inf Boost, Instant Charge, First Person View |
| Stardew Valley 1.6.15 (Switch 2 Edition) | `574807D5DE936E91` | 60 | Freeze Time, Warp To, Instant Machines, Fish Never Escapes |
| Super Mario Bros. Wonder | `EC47E6F8846D2A7B` | 25 | Choose Power-Up, Moon Jump, Infinite Lives, Unlock All Badges |
| Super Smash Bros. Ultimate | `21450C647B8C5940` | 38 | God Mode, Inf Stocks, One-Hit KO, Unlock All Fighters |
| The Legend of Zelda: Breath of the Wild 1.9.0 (Switch 2 Edition) | `417ADA05F4C747CD` | 38 | Multi Jump, Unbreakable Equipment, Get Armor, No Champion Cooldown |
| The Legend of Zelda: Ocarina of Time | `33FA6C2C23848282` | 20 | Multi Jump, Inf Magic, Get Items, Get Masks |
| The Legend of Zelda: Ocarina of Time 1.1.1 | `E0F3CCFAF50065AE` | 20 | Los mismos |
| The Legend of Zelda: Tears of the Kingdom | `6FC84352F8FF2990` | 23 | Unbreakable Equipment, Inf Battery, Multi Jump, Get Swords |
| Yoshi and the Mysterious Book | `893C30E75521AFB8` | 20 | Infinite Flutter, Yoshi Size, Infinite Eggs, Moon Jump |

**¿Otra versión o región?** Si GitHub no tiene para la tuya, el menú ofrece los de otra versión del mismo juego. Encuentran su sitio en el código con patrones, así que muchos pueden funcionar, pero nadie lo ha probado: puede que no hagan nada o que cierren el juego. Guarda antes. Los que necesitan direcciones fijas se quedan fuera.

Algunos se han probado poco. Si uno no funciona, [abre un issue](https://github.com/Talixme/TalNX2/issues) con el juego y el build ID.

## Antes de instalarlo

- **El plugin no tiene contraseña.** Mientras está encendido, cualquier dispositivo de tu red local puede leer y cambiar el juego abierto, sacar capturas, pulsar botones y sustituir el archivo de este plugin. Rechaza las direcciones de fuera de la red local. Úsalo solo en una red de confianza y nunca abras su puerto en el router.
- **No juegues online** con el helper o los cheats puestos.
- Guarda la partida antes. *Watch* y *Break On Write/Access* han cerrado un juego en una consola real.
- Para juegos de Switch 2 y de Switch 1. Por ahora se han probado tres de Switch 1: Bayonetta 3, Mario Kart 8 Deluxe y Super Smash Bros. Ultimate. En nx2-flow, usa para ellos LayeredFS sobre otro juego de Switch 1. Con el Game loader, Bayonetta 3 se colgó y Mario Kart 8 Deluxe se cerró al arrancar.
- Los juegos de 32 bits son nuevos en la 1.10, y solo se han probado con Mario Kart 8 Deluxe en cartucho. En ellos no funcionan los breakpoints, *Watch* ni *Break On Write/Access*, y el Game loader de nx2-flow no puede ejecutarlos.

## Actualizar

Las opciones del menú (pulsa +) y el título de la ventana muestran la versión. Desde la 1.9, los dos se pueden actualizar desde [Releases](https://github.com/Talixme/TalNX2/releases):

- **Consola:** al abrir el menú sale un botón azul si hay una versión nueva. Descarga el plugin, y el overlay para Ultrahand si lo usas, y lo arranca. El juego sigue abierto, pero los cheats se apagan. Desde la 1.12 o anterior, copia tú `talnx2.ovl` esta vez. Solo lo mira con *Get cheats from GitHub* encendido, o cuando pulsas *Look for cheats on GitHub*. Las dos cosas están en las opciones.
- **PC:** abajo sale *Update To*. El programa descarga el zip, lo comprueba y se vuelve a abrir. Tus cheats y ajustes se quedan, y los archivos anteriores van a `Old`. Haz clic en las versiones de al lado para volver a mirar. Si la consola está conectada, su plugin se actualiza justo después. Si no, pulsa *Update Plugin* más tarde.
- **Cheats en el PC:** desde la 1.12, abajo sale un botón cuando en [Cheats](Cheats) hay archivos que no tienes, o más nuevos. Van a la carpeta `Cheats`. Los que hayas cambiado tú se quedan como están. En la consola lo hace el menú, con el juego que esté abierto.

## Necesitas

- kaiHEN del 19 de diciembre de 2026 o posterior
- [nx2-imgui](https://github.com/capibawa/nx2-imgui/releases) 0.11.0 o posterior. Su `nx2-imgui.nso` dibuja el menú, y ahí "Plugin details" enseña la versión, el autor y la página de TalNX2. Con la 0.9, usa TalNX2 1.6.3
- O [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) 2.7.0 o posterior en lugar de nx2-imgui, con kaiHEN 1.0.0 o posterior. Mira [Con Ultrahand](#con-ultrahand)
- Python 3.10 o posterior, de [python.org](https://www.python.org), en el PC

## Instalar

**Consola**

1. Descarga el zip de Releases y extráelo. Deja `PC` y `SD` juntas: *Update Plugin* necesita las dos.
2. Copia `SD/kaihen` a la raíz de la SD. El plugin queda en `/kaihen/plugins/talnx2/talnx2.nso`.
3. Recarga kaiHEN (kaiHEN Updater > Reload kaiHEN).
4. Abre un juego y el menú: mantén C, o pulsa ZL + ZR + -. Dentro, pulsa B para volver, + para las opciones, donde sale la IP de la consola, y R3 para pasar el menú al otro lado.

### Con Ultrahand

1. Copia también `SD/switch` a la raíz de la SD, para que `talnx2.ovl` quede en `/switch/.overlays`. El plugin de `SD/kaihen` sigue haciendo falta.
2. Solo puede funcionar uno de los dos overlays a la vez. Si tienes nx2-imgui, pon un archivo vacío con el nombre `manual.flag` en `/kaihen/plugins/nx2-imgui/flags` para que no arranque. Bórralo para volver a usarlo.
3. Recarga kaiHEN, abre Ultrahand y elige TalNX2 en su lista de overlays. Al cerrarlo, Ultrahand vuelve a estar listo. Los cheats encendidos siguen encendidos.

Si un juego todavía no tiene el helper, abre TalNX2 desde Ultrahand para añadirlo. Hasta entonces, el programa del PC dice que no hay ningún juego abierto, porque Ultrahand se queda con la lista de procesos de la consola.

**PC**

1. Abre `PC/Start.bat`. La primera vez instala los paquetes de Python que faltan.
2. Escribe la IP y pulsa **Connect**.

**El helper** es un módulo pequeño que funciona dentro del juego. El plugin lo pone solo:

- **NUP, con el Game loader de nx2-flow:** entra solo en el juego abierto, sin reiniciarlo. *Mods* y *Code mods* tienen que estar activados en las opciones del juego.
- **LayeredFS:** el plugin lo añade a todos los juegos de la carpeta de nx2-flow antes de que los abras, así que no hay que reiniciar nada. Se puede apagar con *Helper in all games*, en las opciones del menú. Necesita `attach = 1` en `[modules]`, en `/kaihen/config/kaihen.ini`.
- **Solo si el menú muestra *Add helper to this game***, por ejemplo en un juego instalado sin carpeta en nx2-flow, o en uno que ya estaba abierto antes de instalar el plugin: púlsalo, cierra el juego y ábrelo otra vez. Es una vez por juego, y nunca hay que reiniciar la consola.
- **Juegos de Switch 1 instalados y cartuchos:** el menú muestra dos botones, porque la consola no dice de qué tipo es el juego. La mayoría son de 64 bits. Con el helper equivocado el juego no arranca: pulsa *Remove helper from all games* en las opciones del menú sin ningún juego abierto, vuelve a encender *Helper in all games* si lo usas y pon el otro. Mario Kart 8 Deluxe es de 32 bits sin actualizar y de 64 en la 4.0.1, así que cambia el helper si lo actualizas.

## Crear un cheat

1. **Search:** busca el valor, cámbialo en el juego y usa *Next Scan*. Doble clic lo añade a la lista.
2. **Find What Writes**, y haz que el valor cambie en el juego. Las instrucciones que lo escriben salen en *Debugger*.
3. En **Code**, clic derecho en una instrucción: *Turn Into NOP* o *Edit Instruction* para probar en vivo, *Restore Original* para deshacer, *Trace* para ver los registros.
4. *Add Patch To Trainer* o *Add Hook To Trainer*, y ponle nombre en **Trainer**.
5. *Test On Console* para probarlo y *Send To Console* para guardarlo.

Si no hay código que cambiar, *Pointer Search* y *Add To Trainer* crean un cheat que congela el valor.

En un hook, `original` es la instrucción sustituida, `return` vuelve al juego, `ldr w8, {Nombre}` carga un valor editable y `bl main+0x1234` llama al juego. En los de 32 bits es `ldr r0, {Nombre}` o `vldr s0, {Nombre}`, con `push {r4, lr}` y `pop {r4, lr}` alrededor de un `bl`.

## Usar cheats sin el PC

**Desde GitHub:** cuando abres el menú en un juego para el que no tienes cheats, el plugin busca en [Cheats](Cheats) y descarga el archivo de la versión que está abierta. Si el de GitHub es distinto del de tu SD, un botón azul dice *Update cheats from GitHub*. Nunca cambia el tuyo sin que lo pulses, y el antiguo se queda con `.bak` al final. Mira los nombres en GitHub y solo descarga el archivo que necesita. La consola tiene que poder llegar a `api.github.com` y `raw.githubusercontent.com`. No se conecta a nada más. Si no lo quieres, apaga *Get cheats from GitHub* en las opciones.

**Los tuyos:** pon archivos `.tnx` en `/talnx2/cheats` de la SD. El menú muestra el de la versión del juego que está abierta. Todo empieza apagado. Cada uno es para el build ID para el que se hizo.

**Nombres:** `Título_BuildID.tnx`, como `Mario Kart World_D00E4F399E411D06.tnx`. El plugin renombra los que se llamen de otra forma. Si hay varios para la misma versión, se queda el más nuevo y los demás pasan a `.bak`.

Antes de la 1.8 la carpeta era `/talnx2/trainers`. El plugin mueve lo que haya ahí.

**En el menú**

- Los cheats están en pestañas por grupo. L y R pasan de una a otra, o toca la que quieras. Un punto indica dónde hay algo encendido.
- + abre las opciones: la IP de la consola, si están el helper y el programa del PC, el lado de la pantalla, los cheats de GitHub, el helper y *Reload cheat files*. R3 pasa el menú al otro lado en cualquier momento, y ahí se queda.
- Lo que cambia tu partida para siempre sale en naranja, y el menú pregunta antes de encenderlo.
- La consola recuerda los valores que cambiaste y lo que estaba encendido, para cada versión de un juego. Al volver a abrir el juego todo está apagado, y *Turn on the last cheats* lo enciende otra vez. No incluye lo que cambia la partida.

## Compartir tus cheats

Pulsa *Publish...* en la pestaña Trainer:

- **Files And Text For A Post** hace una carpeta con el archivo `.tnx`, un comprimido y el texto para un tema.
- **Promo Image** hace una imagen para él, como [la del principio](#talnx2).
- **La versión del juego** sale de nx2-flow, en la consola. Si TalNX2 no puede verla, te la pregunta antes de hacer cualquiera de las dos cosas.

- El título, los grupos y los nombres salen de tu trainer. Un punto naranja marca lo que cambia la partida para siempre.
- El icono sale de nx2-flow, en la consola, y se queda en la carpeta `Icons` para la próxima vez. Si no hay, pulsa *Choose Icon...*.
- Puedes añadir una foto del juego o hacerla con *From The Console*. Arrástrala para moverla y usa la rueda del ratón para ampliarla.
- El color principal sale de la foto, o del icono si no hay foto. El fondo puede ser claro u oscuro.
- La primera vez instala Pillow. No necesita Claude.

Si los números significan algo, escribe nombres en el valor, como `1:Super;2:Fire`, y el menú muestra una lista. Marca *Changes the save forever* cuando sea así.

## Claude

En Claude Desktop, abre **Configuración > Extensiones**, arrastra `PC/TalNX2.mcpb` y elige la carpeta `PC` que extrajiste. Abre antes `Start.bat` una vez. Para las capturas de pantalla, el álbum de la consola tiene que guardarse en la SD. El mando virtual es un mando más, así que los juegos de un jugador preguntan cuál usar, antes y después. El programa solo acepta órdenes de tu propio PC, con la clave de `PC/mcp_key.txt`. Se crea al abrirlo por primera vez. No la compartas.

## Compilar

Con git y Docker:

```sh
sh build.sh
```

Descarga nx2-imgui 0.11.0, compila el plugin y el overlay para Ultrahand con sus herramientas y los pone en `SD`. `python extension/pack.py` crea la extensión.

## Créditos

De Talixme. Hecho sobre [nx2-imgui](https://github.com/capibawa/nx2-imgui), de capibawa. [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) es de ppkantorski. La interfaz de los `.nxh` es la de [nx2-flow](https://github.com/Olmectron/nx2-flow), de Olmectron. Usa libounce y libkaihen, de ouncebrew, y [Dear ImGui](https://github.com/ocornut/imgui), de Omar Cornut.

[MIT](LICENSE). Las licencias de las librerías están en [licenses.txt](licenses.txt). Sin relación con Nintendo. No incluye archivos de juegos.
