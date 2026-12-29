<h1 align="center"><img src="assets/logo.png" alt="Halo: Co Op Evolved" width="760"></h1>

**Español** · [English](README.md)

Campaña de **Halo: Combat Evolved** (Halo: The Master Chief Collection, Steam) para **4 jugadores**,
cada uno en su PC y con su propia pantalla completa, conectados por **Radmin VPN** al PC del host.

El juego corre una sola vez, en el PC del host, con la pantalla dividida entre los jugadores (2, 3 o 4). Co Op
Evolved le manda a cada amigo solo su parte de la pantalla más el sonido del juego, y recibe sus controles. Durante
las cinemáticas todos ven la pantalla entera.

<p align="center">
  <img src="assets/screenshots/how-it-works.gif" alt="La pantalla dividida en el PC del host y la parte que recibe cada amigo" width="640">
  <br><em>La pantalla dividida en el PC del host, y la parte que cada amigo ve a pantalla completa</em>
</p>

Es un solo programa, `CoOpEvolved.exe`, para todos: el host elige **Crear partida** y los amigos **Unirse**, con
las pestañas de arriba a la derecha. Viene en **inglés** por defecto; cámbialo a **Español** con las pestañas
**EN | ES** de al lado.

## Características

- **La campaña de Halo CE con 2, 3 o 4 jugadores**, cada uno en su pantalla, con mando o con teclado y mouse.
- **Los amigos no necesitan Halo, Steam ni MCC**: solo `CoOpEvolved.exe` y Radmin VPN.
- **Poco retraso**: el video se codifica y decodifica en la GPU NVIDIA, a 30, 60 o 120 FPS.
- **Colores de armadura, skins y nombres** sobre cada jugador.
- **Menú en el juego (F2)** para reaparecer, suicidarse o ir junto a otro jugador cuando alguien se atasca. El host
  también puede matar, teletransportar o expulsar a un amigo, y decide si los amigos pueden teletransportarse.
- **Friendly fire por jugador**: el host elige quién puede herir a los demás.
- **Cinemáticas y subtítulos** para cada jugador.
- En **español e inglés**.

<table>
  <tr>
    <td width="50%"><img src="assets/screenshots/four-players-pillar-of-autumn.jpg" alt="Cuatro jugadores en The Pillar of Autumn"></td>
    <td width="50%"><img src="assets/screenshots/riding-in-the-pelican.jpg" alt="Un jugador a pantalla completa, viajando en el Pelican"></td>
  </tr>
  <tr>
    <td align="center"><em>Cuatro jugadores en The Pillar of Autumn</em></td>
    <td align="center"><em>Un jugador a pantalla completa, viajando en el Pelican</em></td>
  </tr>
</table>

## Descarga

**[Descarga la última versión](https://github.com/koratsolutions-code/Halo-Co-Op-Evolved/releases/latest)**: en *Assets* descarga `HaloCoOpEvolved-vX.Y.Z.zip`.
**No** necesitas compilar ni instalar herramientas de programación.

1. Descomprímelo (clic derecho → *Extraer todo...*).
2. Todos (host y amigos) usan la carpeta `CoOpEvolved/`. Cópiala donde quieras.
3. No hay instalador aparte: en el host, `CoOpEvolved.exe` instala el mod en el juego por sí solo.

| Archivo en `CoOpEvolved/` | Qué es |
|---------------------------|--------|
| `CoOpEvolved.exe` | El programa: panel del host o cliente, se elige arriba a la derecha |
| `VERSION.dll` | El mod dentro del juego. Solo lo necesita el host: el programa lo instala solo |
| `README.txt` / `LEEME.txt` | Instrucciones cortas |
| `LICENSE.txt` / `THIRD-PARTY-NOTICES.txt` | Licencias de Co Op Evolved y de las librerías que incluye |

---

## Requisitos

**Host**
- Halo: The Master Chief Collection en **Steam** (versión 1.3528.0.0).
- GPU NVIDIA (GTX 900 o más nueva) con drivers al día: el video se codifica con NVENC.
- Unos **10 Mbps de subida por amigo a 60 FPS** (30 Mbps para 3 amigos).
- [Radmin VPN](https://www.radmin-vpn.com/) instalado y en la misma red que tus amigos.
- Windows 10 versión 2004 o más nuevo (para capturar solo el sonido del juego).

**Cada amigo**
- Windows 10/11 con GPU NVIDIA y drivers al día (el video se decodifica con NVDEC).
- Radmin VPN en la misma red que el host.
- Mando de Xbox, o teclado y mouse.
- **No** necesitan Halo, Steam ni MCC.

No hay que instalar nada más: los 4 jugadores locales vienen integrados en el mod, sin drivers extra.

---

## Cómo jugar (host)

<p align="center">
  <img src="assets/screenshots/host-panel-es.png" alt="Panel del host" width="860">
  <br><em>El panel del host con dos amigos conectados</em>
</p>

1. Abre `CoOpEvolved.exe` y elige **Crear partida** arriba a la derecha (desde ahí abre siempre en ese modo).
   Con MCC cerrado, busca el juego en tus bibliotecas de Steam e **instala o actualiza `VERSION.dll` solo**
   en la carpeta `mcc\binaries\win64` del juego. **No lo cierres mientras jueguen.**
2. Arriba sale tu **IP de Radmin**: pásasela a tus amigos (botón *Copiar*).
3. Escribe tu nombre en **Nickname** y elige tu color en **Armadura** y tu **Skin** (tarjeta del jugador 1).
4. Presiona **Abrir MCC** y en la ventana de Steam elige **"Play Halo: MCC (Anti-Cheat Disabled)"**.
5. Empieza una misión de la campaña de Halo CE: tiene **tantos jugadores como amigos conectados**, sin ningún
   menú extra (ver *Jugadores y quien llega tarde*).
6. Activa los **gráficos clásicos** (tecla **Tab** en el juego): con los gráficos nuevos solo se ven 2 jugadores.
7. Deja la ventana del juego **activa** (al frente) mientras juegan: si cambias a otra ventana, MCC deja de
   leer los mandos.

El jugador 1 (tú) juega con **teclado y mouse**.

### Jugadores y quien llega tarde
- Cuando una misión empieza **desde el menú de MCC**, tiene al jugador 1 más todos los amigos hasta el número de
  jugador conectado más alto: con el jugador 2 conectado son 2 jugadores, con el 2 y el 3 son 3. Cada amigo
  conserva su número, así que si están el 2 y el 4 son 4 y el 3 queda quieto. Pídeles a tus amigos que usen el 2,
  el 3 y el 4 en ese orden.
- La pantalla se reparte según eso: **2 jugadores** = mitades arriba y abajo; **3 jugadores** = el jugador 1 en la
  mitad de arriba, el 2 abajo a la izquierda y el 3 abajo a la derecha; **4 jugadores** = cuartos.
- Un amigo que se conecta **con la misión ya empezada** mira la pantalla entera con un aviso, y tú ves
  *"1 amigo(s) esperando entrar"* arriba en tu pantalla. Para que entre, abre el menú del host (**F2**) y presiona
  **Recargar misión**: la misión empieza otra vez desde el principio con todos los conectados. Reiniciar desde el
  menú de pausa de MCC deja los mismos jugadores. *Recargar misión* solo está disponible mientras alguien espera.

### Jugadores 3 y 4 en la campaña
Las misiones originales solo tienen lugar para 2 jugadores. Con 3 o 4 jugadores el mod se encarga del resto:
- **Al empezar una misión:** el jugador 3 aparece junto al jugador 1 y el 4 junto al 2, en un lugar donde uno de
  ellos acaba de estar (así nadie queda dentro de una pared). Si los jugadores 1 y 2 todavía no se movieron,
  esperan un momento hasta que uno de ellos dé unos pasos.
- **Pelican y otros vehículos:** cuando la misión sube a los jugadores 1 y 2 a un vehículo (por ejemplo el Pelican
  del principio de *The Silent Cartographer*), los jugadores 3 y 4 se sientan en un asiento libre a su lado. Si no
  hay asiento libre viajan escondidos con ellos y aparecen a su lado cuando se bajan.
- **Movimientos del guion:** lo que la misión le hace al jugador 1 (subirlo a un Pelican, bajarlo, moverlo o congelarlo
  para una cinemática) también le pasa al jugador 3, y el 4 copia al 2 de la misma forma.
- **Reaparecer:** un jugador muerto vuelve en unos 3 segundos, aunque haya combate.
- **Vehículos extra:** en *Halo*, con 4 jugadores, aparece un segundo Warthog junto al que suelta el Pelican. En
  *Two Betrayals* hay un Banshee extra por cada jugador después del segundo, en cada lugar donde la misión deja dos.

### Carpeta del juego
Para encontrar la carpeta `mcc\binaries\win64` del juego: en Steam, clic derecho en
**Halo: The Master Chief Collection → Administrar → Ver archivos locales**, y entra a `mcc` → `binaries` →
`win64`.

### Video
El panel muestra la línea **Video**: unos segundos después de abrir MCC dice *Video listo* con la resolución
del juego, y cada tarjeta de jugador muestra los FPS y Mbps que recibe ese amigo. El selector **Video a
30/60/120 FPS** elige cuánto mandar: más FPS = menos retraso, pero más subida. Cada amigo recibe su parte de la
resolución del juego (con el juego a 2560x1440 y 4 jugadores, cada uno ve 1280x720; con 2 jugadores, el jugador 2
recibe una franja ancha de 2560x720).

### Cinemáticas
Halo dibuja las cinemáticas una sola vez sobre toda la pantalla. Mientras dura una, cada amigo recibe **la
pantalla entera** (reducida a su tamaño) en vez de su cuarto, y al terminar vuelve a su cuarto. **Cinemáticas
completas para los amigos** lo desactiva.

### Subtítulos
MCC dibuja los subtítulos una sola vez, centrados en toda la pantalla dividida, así que con 3-4 jugadores quedan
cortados entre las partes de abajo y las de arriba no los ven. **Subtítulos para cada jugador** (activado por
defecto) copia la línea de subtítulos en la parte de cada jugador, incluido el jugador 1 con F6, sobre una banda
oscura para que se lea bien. Cada amigo puede quitar su copia con **Subtítulos** en F2.

**Ocultar los subtítulos de MCC** los oculta para todos (vale al empezar una misión) y entonces los amigos tampoco
pueden activarlos. No cambia tu configuración de MCC: desmárcala para que vuelvan. Si los subtítulos están
apagados en las opciones de MCC, no hay nada que copiar.

### Audio
Co Op Evolved captura **solo el sonido de MCC** (no Discord, música ni otras apps) y manda la misma mezcla a
cada amigo (~0,1 Mbps cada uno). El panel muestra *Audio activo* mientras MCC está abierto.

### Nombres sobre los jugadores
El mod del juego dibuja el nombre de cada jugador sobre su personaje, en tu pantalla y en el video de cada
amigo. Los nombres se ven a través de las paredes y se achican y aclaran con la distancia. El nombre del
jugador 1 es el **Nickname** del panel; los jugadores 2-4 usan el que escribieron en su cliente.
- **Mostrar nombres sobre los jugadores** los activa o desactiva.
- Si los nombres no quedan justo sobre los personajes, ajusta **FOV del juego** al campo de visión del juego.
- Los nombres aparecen unos segundos después de cargar cada nivel.

### Jugador 1 a pantalla completa
Por defecto ves toda la pantalla dividida. Con **Jugador 1 a pantalla completa (F6 en el juego)** marcado, ves
solo tu parte (arriba a la izquierda) estirada a todo tu monitor; tus amigos siguen recibiendo la suya.
- **F6** cambia entre pantalla completa y dividida mientras juegas (el juego tiene que ser la ventana activa).
  La casilla del panel solo elige cómo empieza.
- Los menús de pausa de MCC se dibujan para toda la pantalla, así que a pantalla completa se ven cortados:
  presiona **F6** para usarlos en pantalla dividida. Las cinemáticas se ven enteras.
- Tu imagen es tu parte de la resolución del juego estirada: con más resolución en el juego se ve más nítido
  (a 2560x1440 con 4 jugadores tu parte es 1280x720). Con 2 o 3 jugadores tu parte es una franja ancha: se
  muestra sin estirar, con franjas negras arriba y abajo.

### Menú del host en el juego (F2)
Mientras juegas, presiona **F2** (con el juego como ventana activa) o mantén **View/Back** del mando 1 segundo
para abrir el menú de Co Op Evolved sobre el juego, sin salir de MCC. Tiene tu color de armadura y tu skin, el
jugador 1 a pantalla completa (lo mismo que F6), los nombres sobre los jugadores, las cinemáticas completas, las
opciones de subtítulos (incluida **También en mi parte**, la copia de los subtítulos en tu parte con F6) y quién
está conectado. Los cambios se guardan en el panel como si los hubieras hecho ahí.

<p align="center">
  <img src="assets/screenshots/host-menu-es.png" alt="Menú F2 del host en el juego" width="420">
  <br><em>El menú F2 del host</em>
</p>

- **Friendly fire**, una casilla por jugador (P1 a P4): sin marcar, ese jugador ya no puede herir a los demás. Es lo mismo que
  el botón del panel (ver *Panel del host*).
- Junto a cada amigo: **Reaparecer** (lo vuelve a meter en el mapa), **Teletransportar** (lo trae a tu lado), **Matar**
  (su personaje muere y reaparece, para alguien que quedó atascado) y **Expulsar** (pregunta antes). **Recargar misión**
  deja entrar a los amigos que llegaron tarde.
- Mouse, flechas + Enter, o la cruceta + A del mando. **F2**, **Esc** o **B** lo cierran (Esc además abre la pausa de
  MCC, como siempre); Retroceso cierra una lista abierta.
- Solo lo ves tú: no sale en el video de tus amigos. Tu personaje se queda quieto mientras está abierto.

### Ir junto a un jugador, Reaparecer y Suicidarse (F2)
Todos los jugadores los tienen en su menú F2 (el host en el F2 del juego, los amigos en el F2 de su cliente):
- **Ir junto a P1…P4**: tu personaje aparece al lado de ese jugador. Si va en un vehículo con un asiento libre,
  te sientas a su lado; si tú vas en un vehículo, primero te bajas. Sirve cuando alguien se queda atascado, se
  queda atrás o termina fuera del mapa. Solo puede usarlo el host, salvo que marque **Los amigos pueden
  teletransportarse** en su panel o en su menú F2 (apagado de fábrica).
- **Reaparecer**: vuelve a meter a tu personaje en el mapa donde está (o junto a un compañero si está en el vacío).
  Úsalo cuando los demás no te ven o no recibes daño: el juego cree que estás fuera del mapa.
- **Suicidarse** (pregunta antes): tu personaje muere y reaparece como después de cualquier muerte. Si todos los
  demás también están muertos, el juego vuelve al último checkpoint, como en el cooperativo normal.
- **Suicidarse** y el **Matar** del host funcionan en cualquier momento, también en una cinemática o con el personaje
  congelado. Los demás esperan a que termine la cinemática.
- Los amigos necesitan la v1.0.2 o más nueva; un cliente anterior simplemente no los muestra.

### Colores de armadura
La personalización de armadura de MCC solo vale en multijugador, así que el mod del juego pinta la armadura
de cada jugador en la campaña. El jugador 1 la elige en **Armadura** (tarjeta del jugador 1); los jugadores
2-4 en **Color de armadura** de su cliente (también en F2 durante la partida). Están los 18 colores de Halo CE
más **Por defecto** (el verde oliva de siempre), **Más colores...** para elegir cualquier color y **Arcoíris
(Gaylo)**, que va pasando por todos los colores. El color se vuelve a poner solo al reaparecer o al cargar otro
nivel, y cada tarjeta de jugador lo muestra. Solo pinta a Master Chief: un jugador con otra skin conserva los
colores propios de ese personaje (su color vuelve cuando regresa a Master Chief).

### Skins
Cada jugador puede verse como otro personaje de Halo CE y seguir siendo Master Chief en todo lo demás (hitbox,
velocidad, salto). El jugador 1 la elige en **Skin** (tarjeta del jugador 1); los jugadores 2-4 en **Skin** de
su cliente (también en F2 durante la partida). Cada tarjeta de jugador muestra la skin de ese amigo.

Skins: Master Chief, Marine, Marine con armadura, Tripulante, Capitán Keyes (campaña), Capitán Keyes (gala),
Jenkins, Marine Flood, Elite y Sargento Johnson (el marine con armadura con la cara y los brazos de Johnson).
- Una skin solo existe en las misiones que tienen a ese personaje. Con una misión cargada, el selector muestra
  en gris las que no tiene; si la tuya no está, en esa misión eres Master Chief.
- Una skin nueva se ve **la próxima vez que reapareces**: el cuerpo que tienes conserva su aspecto hasta morir.
- Las misiones que empiezan con una cinemática que coloca a los jugadores (por ejemplo *Halo*, con la cápsula)
  empiezan con todos como Master Chief; cada jugador recibe su skin al reaparecer por primera vez.
- Solo cambia el aspecto: los disparos siguen dando donde estaría el cuerpo de Master Chief.

### Probar los mandos
El botón **Mover** de cada jugador hace que su personaje camine adelante, atrás, a los lados, gire y salte
(unos 10 segundos). Después el juego vuelve al frente.

### Jugar como cliente en el mismo PC
Para probar, puedes abrir `CoOpEvolved.exe` otra vez con el host abierto: esa ventana se abre sola en **Unirse
a una partida** (conéctate a `127.0.0.1`). Solo puede haber un host por PC: una segunda ventana de host se abre
en gris y no hace nada.

### Primera vez: firewall
La primera vez que creas una partida, Windows pregunta si permitir el acceso a la red. Marca **redes privadas y
públicas** (Radmin VPN suele ser una red pública) y acepta. Si no aparece y tus amigos no pueden conectarse,
permite `CoOpEvolved.exe` en *Firewall de Windows → Permitir una aplicación*.

### Seguridad
- El host solo atiende a **Radmin VPN** (26.x.x.x), tu **red local** y tu propio PC. Los paquetes que llegan
  de internet se ignoran, aunque el puerto esté abierto en el firewall o redirigido en tu router. No necesitas
  (ni debes) abrir ningún puerto.
- Cualquiera de tu red de Radmin puede tomar un jugador libre: protege la red de Radmin con contraseña y
  compártela solo con tus amigos. **Expulsar** saca a alguien en cualquier momento.
- El mod del juego cambia el juego solo mientras corre: los 4 jugadores locales, los controles de los
  jugadores 2-4, los colores de armadura, las skins y las cinemáticas. No toca tus archivos, tu cuenta de
  Steam ni tu perfil de MCC.
- `coopevolved-host.log` y `coopevolved-cliente.log` guardan los nombres e IPs de Radmin de tus amigos. Se quedan
  en tu PC: no los publiques.

### Panel del host
Arriba: las pestañas **Crear partida | Unirse** y el idioma. Después **Conexión** (tu IP de Radmin, estados, Abrir
MCC, FPS del video), **Opciones** y el **Panel de admin**, ordenado como la pantalla dividida: una tarjeta por
jugador. Cada amigo conectado muestra su nombre,
su IP, cuántos controles por segundo llegan (unos 250 es lo normal) y el video que recibe. **Expulsar** lo
desconecta (puede volver a conectarse al cabo de un minuto).

**Desactivar friendly fire**, en la tarjeta de cada jugador (también la tuya): los disparos, granadas, golpes y vehículos de ese
jugador ya no hieren a los demás jugadores. Sigue hiriendo a enemigos, marines y a sí mismo, y los demás todavía
pueden herirlo a él. Presiónalo otra vez para volver atrás. Vale al momento, también en plena misión, y también puedes cambiarlo en tu menú F2. Es del número de jugador, no
de la persona: sigue igual si otro toma ese lugar, y para la próxima vez que jueguen.

El panel guarda tu nickname, tu color de armadura, tu skin, el idioma,
los FPS y lo de los nombres en `coopevolved-host.ini`, junto a `CoOpEvolved.exe`.

### Problemas comunes
- **"Mod del juego: VERSION.dll de otro mod":** la carpeta del juego tiene un `VERSION.dll` de otro mod, así que Co
  Op Evolved no lo reemplazó. Presiona **Instalar mod** para reemplazarlo (ese otro mod deja de funcionar).
- **MCC normal no abre (error 0xc000007b, Easy Anti-Cheat "archivo de sistema no confiable"):** el mod sigue en
  el juego. Presiona **Quitar mod** en el panel del host con MCC cerrado (ver *Jugar MCC normal*).
- **El juego no tiene los jugadores que debería:** la cantidad se fija al empezar la misión desde el menú de
  MCC (ver *Jugadores y quien llega tarde*). Revisa que el panel muestre en verde *4 jugadores: integrado* y que
  `VERSION.dll` esté instalado (punto *Mod del juego*). Solo funciona con MCC 1.3528 de Steam.
- **Video: el juego no responde:** espera unos 10 segundos después de abrir MCC. Si sigue, revisa que el panel
  muestre en verde *Mod del juego* y mira `coopevolved-juego.log` en la carpeta `mcc\binaries\win64`.
- **No salen nombres sobre los jugadores:** revisa que *Mostrar nombres sobre los jugadores* esté activado y
  espera unos segundos después de cargar el nivel. Los nombres solo funcionan con MCC versión 1.3528.

### Problemas conocidos con 4 jugadores
- Alguien queda fuera del mapa, congelado o invisible para los demás, casi siempre después de una cinemática →
  **Reaparecer** en F2. Si no basta, el host puede presionar **Teletransportar** junto a su nombre.
- Con los gráficos remasterizados solo se ven los jugadores 1 y 2 → usa los gráficos clásicos (Tab).
- Terminar un nivel con 4 jugadores congelaba el juego; el mod trae un arreglo, pero si igual pasa, guarda y
  reinicia la misión.

---

## Cómo jugar (amigos)

Para los jugadores 2, 3 y 4. **No** necesitas Halo, Steam ni MCC: el juego corre en el PC del host.

### Antes de la primera vez
1. **Radmin VPN:** instala [Radmin VPN](https://www.radmin-vpn.com/) y únete a la red del host
   (*Red → Unirse a una red existente*, con el nombre y la contraseña que te da el host).
2. **Drivers de NVIDIA:** actualiza los drivers de tu GPU NVIDIA (GeForce Experience / NVIDIA App, o
   nvidia.com).
3. **El programa:** descarga la [última versión](https://github.com/koratsolutions-code/Halo-Co-Op-Evolved/releases/latest) (*Descarga*), descomprímela y copia la carpeta `CoOpEvolved/` donde quieras. No
   hay que instalar nada más.

### Cada vez que juegues
1. Revisa que Radmin VPN esté **encendido** y que el host aparezca conectado en tu red de Radmin.
2. Abre `CoOpEvolved.exe`. La primera vez Windows puede mostrar "Windows protegió su PC":
   *Más información → Ejecutar de todas formas*. Si abre el panel del host, elige **Unirse**
   arriba a la derecha.
3. Llena el menú (se guarda todo para la próxima vez):
   - **IP de Radmin del host:** el host la ve arriba en su Co Op Evolved (botón *Copiar*).
   - **Tu nombre:** sale sobre tu personaje para todos.
   - **Color de armadura:** tu color en la campaña.
   - **Skin:** el personaje que pareces (ver *Skins* en la parte del host).
   - **Jugador:** **2** (arriba a la derecha), **3** (abajo a la izquierda) o **4** (abajo a la derecha).
     Cada amigo uno distinto; usa siempre el mismo.
   - **Mando** o **Teclado y mouse**.
4. Presiona **Conectar**. Cuando el host abre el juego, el cliente pasa a **pantalla completa** con tu parte
   de la pantalla y el sonido del juego. Si te conectas **con la misión ya empezada**, miras la pantalla entera
   hasta que el host la recargue (F2 → *Recargar misión*).
5. Para salir: **F2 → Desconectar**, o cierra la ventana.

### Teclas
<p align="center">
  <img src="assets/screenshots/friend-menu-es.png" alt="Menú F2 de un amigo" width="420">
  <br><em>El menú F2 de un amigo</em>
</p>

| Tecla | Qué hace |
|-------|----------|
| **F2** | Menú: ir junto a un jugador, reaparecer, suicidarse, color de armadura, skin, volumen, subtítulos, sensibilidad, controles, desconectar |
| **F1** | Estadísticas: ping, FPS del video, Mbps, fotogramas perdidos |
| **F3** | Silenciar / activar el sonido del juego |
| **F11** o **Alt+Enter** | Pantalla completa / ventana |
| **Esc** | Suelta el mouse (teclado y mouse) |
| **+ / -** | Sensibilidad del mouse (0,1x a 99x) |

- Con **mando** no hace falta nada más (se recomienda un mando de Xbox).
- Solo el host (jugador 1) puede pausar: el menú de pausa de MCC solo le responde a él.
- Con **teclado y mouse** haz clic en el video para capturar el mouse. La lista completa de teclas está en
  `CoOpEvolved/LEEME.txt` y en F2 → *Controles del teclado*. Las teclas son las mismas del teclado de fábrica del
  jugador 1 (R recarga, E es acción, 1 o flecha arriba es la linterna), sin importar qué configuración de control
  eligió el host en MCC.
- Con **mando**, los jugadores 2-4 usan la distribución estándar: A salta, B golpea, X recarga, Y cambia de arma,
  RB acción, LB cambia de granada, LT granada, RT dispara, cruceta arriba linterna.
- **Mira directa (soporte de mouse)** (teclado y mouse, en el menú o F2): el mouse gira tu cámara directo,
  como Halo en PC, en vez de mover el stick derecho del mando (sin zona muerta ni aceleración del stick). A su
  lado, *activa* significa que está funcionando; si el juego del host todavía no puede usarla, se usa el stick
  como antes. El panel del host muestra *mira con mouse* en tu tarjeta. Ajústala con **+ / -**. Se activa apenas
  aparece tu personaje, con el aviso *"Mouse activado: puedes apuntar con el mouse"*.
- **Subtítulos** (F2): la línea de subtítulos de MCC copiada en tu parte de la pantalla. Desmárcala si no la
  quieres; queda gris cuando el host desactivó los subtítulos.
- Si el video se congela un momento por paquetes perdidos, se recupera solo en menos de medio segundo.
- El **volumen del juego** se ajusta con el control del menú principal o en F2 (se guarda); **F3** silencia.

### Problemas comunes (amigos)
- **"El host no responde":** revisa la IP, que Radmin VPN esté conectado (haz ping al host desde Radmin) y
  que el host tenga Co Op Evolved abierto en **Crear partida**.
- **"Esperando video...":** el host todavía no abre MCC, o su panel muestra que falta el mod del juego.
- **Escuchas el juego pero no llega el video:** pídele al host que mire tu tarjeta en su panel. Si muestra más de 0 fps,
  el firewall de tu PC está bloqueando el video: permite `CoOpEvolved.exe` en *Firewall de Windows → Permitir una
  aplicación*, con redes privadas y públicas marcadas.
- **"Ese jugador ya está ocupado":** otro amigo eligió tu número; elige otro.
- **"Entraste con la misión ya empezada":** estás mirando; jugarás cuando el host recargue la misión
  (F2 → *Recargar misión*).
- **"Tu cliente y el del host son de versiones distintas":** el host y tú tienen que usar la misma versión de Co Op Evolved; descárgala de nuevo.
- **Pantalla negra o error de NVIDIA en un portátil:** *Configuración de Windows → Pantalla → Gráficos* →
  pon `CoOpEvolved.exe` en **Alto rendimiento**.
- **Tu personaje no se mueve:** el juego tiene que ser la ventana activa en el PC del host; avísale.
- Si algo falla, mándale al host tu `coopevolved-cliente.log` (junto a `CoOpEvolved.exe`) por privado.

---

## Compilar desde el código (opcional)

**Solo si quieres cambiar el código.** Para jugar usa los archivos que ya vienen en `CoOpEvolved/` (ver
*Descarga*).

1. **Instala Visual Studio** (gratis):
   1. Entra a <https://visualstudio.microsoft.com/downloads/> y descarga **Visual Studio Community**.
   2. Abre el instalador. En la pestaña **Cargas de trabajo** marca **Desarrollo para el escritorio con C++**
      y presiona **Instalar**. Descarga varios GB y tarda un rato; no hace falta cambiar nada más.
   3. Cuando termine puedes cerrar Visual Studio: no tiene que quedar abierto.
2. **Descarga el código**: botón verde **Code** → **Download ZIP**, y descomprímelo.
3. **Compila**: en la carpeta descomprimida, haz doble clic en **`build.cmd`**.
   - Si Windows muestra "Windows protegió su PC": *Más información → Ejecutar de todas formas*.
   - Se abre una ventana negra. La primera vez tarda unos minutos; después es mucho más rápido.
   - Termina con **`DONE: ...`** y *Presione una tecla*: los archivos nuevos ya están en `CoOpEvolved/`.
   - Si termina con **`BUILD FAILED`**, lee los mensajes de arriba. Las causas más comunes: Visual Studio se
     instaló sin *Desarrollo para el escritorio con C++* (abre *Visual Studio Installer* → **Modificar** y
     márcalo), o `CoOpEvolved.exe` estaba abierto al compilar.

La compilación también crea una carpeta `build/` con archivos temporales; puedes borrarla.

---

## Jugar MCC normal (con el anticheat)

Mientras el mod está en la carpeta del juego, MCC no abre con el anticheat (error `0xc000007b` y un aviso de Easy
Anti-Cheat de "archivo de sistema no confiable"). Para jugar MCC normal o en línea, cierra MCC y presiona
**Quitar mod** en el panel del host. Para volver a jugar Co Op Evolved presiona **Instalar mod**, o simplemente
abre Co Op Evolved como host: instala el mod solo cuando MCC está cerrado.

## Desinstalar

Presiona **Quitar mod** en el panel del host (con MCC cerrado). Borra `VERSION.dll`, `coopevolved-juego.ini` y
`coopevolved-juego.log` (y los logs de las últimas 3 partidas, `-1` a `-3`) de la carpeta `mcc\binaries\win64` del juego; también puedes borrarlos a mano.
Después en Steam: clic derecho en MCC → Propiedades → Archivos instalados → **Verificar integridad**.
Por último borra la carpeta `CoOpEvolved`: sus archivos `.ini` y `.log` son el único otro lugar donde Co Op Evolved
guarda algo (tu configuración, y los nombres e IPs de Radmin de los jugadores que se conectaron). No escribe nada
en el registro ni en ningún otro lado.

## Privacidad

Co Op Evolved no tiene cuentas, publicidad, estadísticas de uso ni servidores propios. El video, el sonido, los
controles, los nombres, los colores y las skins solo viajan entre el PC del host y los de los amigos, por su propia
red de Radmin VPN. No se envía nada a los autores ni a nadie más.

## Agradecimientos

Gracias a MrSpearAttic, Red, Faxtron y Lordsbel por las pruebas <3

## Aviso legal

Halo: Co Op Evolved es un proyecto gratuito hecho por fans. No está hecho, afiliado ni respaldado por Microsoft,
Xbox Game Studios ni Halo Studios. Halo y Halo: The Master Chief Collection son marcas registradas de Microsoft. El
host necesita su propia copia de Halo: The Master Chief Collection en Steam; el mod no trae archivos del juego.
El mod solo funciona con el anticheat de MCC desactivado (solo campaña, sin partidas en línea). Se entrega "tal
cual", sin garantía: úsalo bajo tu propia responsabilidad.

El código se publica con la [licencia MIT](LICENSE); las librerías de `deps/` mantienen sus propias licencias
(ver [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)).
