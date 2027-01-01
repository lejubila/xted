# xted

Editor di testo da terminale per Linux, scritto in **C99** con la sola libc POSIX.
Un unico binario, senza ncurses né altre librerie: il terminale è controllato a mano con
termios e sequenze ANSI. Parte in meno di 50 ms e il binario statico resta sotto 1 MB.

Il nome è `xted` (X = Unix/Linux, T = text/terminal, ED = editor); `make install` crea anche
il collegamento breve `xt`.

Comandi non modali e scorciatoie familiari (Ctrl+S, Ctrl+C, Ctrl+V, Ctrl+Z), come negli
editor grafici. Per scrivere codice ha evidenziazione della sintassi, indentazione
automatica, suggerimenti dei simboli, snippet, multi-cursore, folding e salto alle
definizioni, tutto interno: non serve alcun language server.

## Indice

- [Installazione](#installazione)
- [Uso](#uso)
- [Funzioni](#funzioni)
- [Scorciatoie](#scorciatoie)
- [Command palette](#command-palette-altx)
- [Configurazione](#configurazione)
- [Temi e linguaggi dell'utente](#temi-e-linguaggi-dellutente)
- [Snippet](#snippet)
- [Macro](#macro)
- [AI](#ai)
- [Sviluppo](#sviluppo)
- [Stato del progetto](#stato-del-progetto)
- [Licenza](#licenza)

## Installazione

### Installazione rapida (binario pronto)

Su Linux (x86_64, aarch64 e i Raspberry Pi: armv7 e armv6) basta una riga, senza compilare nulla:

```
curl -fsSL https://github.com/lejubila/xted/releases/latest/download/install.sh | sh
```

Lo script scarica l'ultima release, la controlla con `SHA256SUMS` e installa il binario statico, il
collegamento `xt`, il catalogo italiano e le pagine del manuale: da utente normale in `~/.local`
(senza `sudo`; se `~/.local/bin` non è nel `PATH` dice la riga da aggiungere), da root in
`/usr/local`. Funziona con `curl` o `wget` e con qualsiasi `sh`. Rilanciato, aggiorna.
Sceglie da solo il binario del processore (`uname -m`): `aarch64` per i sistemi a 64 bit (anche
Raspberry Pi OS a 32 bit su un Pi 4 o 5, che ha il kernel a 64 bit), `armv7` per Pi 2, 3 e 4 con
un sistema a 32 bit, `armv6` per Pi 1 e Zero.

```
curl -fsSL https://github.com/lejubila/xted/releases/latest/download/install.sh | sudo sh   # in /usr/local
curl -fsSL .../install.sh | PREFIX=/opt/xted sh               # in un'altra cartella
curl -fsSL .../install.sh | XTED_VERSION=0.9.0 sh             # una versione precisa
curl -fsSL .../install.sh | sh -s -- --uninstall              # lo toglie (stesso PREFIX)
```

Chi preferisce leggere lo script prima di eseguirlo:

```
curl -fsSLO https://github.com/lejubila/xted/releases/latest/download/install.sh
less install.sh
sh install.sh
```

Se installando altrove (per esempio con `sudo`) trova in `~/.local` un'installazione precedente,
che avrebbe la precedenza nel menu e nel `PATH`, lo script lo segnala e dice come toglierla.
`--uninstall` toglie anche i resti di un'installazione il cui binario è stato cancellato a mano.

Gli stessi file si scaricano anche a mano dalla pagina delle
[release](https://github.com/lejubila/xted/releases).

### Pacchetti delle distribuzioni Linux

Ogni release ha anche i pacchetti, senza dipendenze (il binario è statico). Si scarica quello del
proprio sistema dalla pagina delle [release](https://github.com/lejubila/xted/releases) e si
installa dalla cartella in cui si trova:

| Distribuzione | File | Comando |
|---|---|---|
| Debian, Ubuntu, Mint, Raspberry Pi OS | `xted_<v>_<amd64, arm64, armhf>.deb` | `sudo apt install ./xted_….deb` |
| Fedora, RHEL | `xted-<v>-1.<x86_64, aarch64, armv7hl>.rpm` | `sudo dnf install ./xted-….rpm` |
| openSUSE | lo stesso `.rpm` | `sudo zypper install --allow-unsigned-rpm ./xted-….rpm` |
| Alpine | `xted_<v>_<x86_64, aarch64, armv7, armhf>.apk` | `apk add --allow-untrusted ./xted_….apk` |
| Arch, Manjaro | `xted-<v>-1-<x86_64, aarch64, armv7h>.pkg.tar.zst` | `sudo pacman -U ./xted-….pkg.tar.zst` |

Installano tutto in `/usr`: `xted` e `xt`, il catalogo italiano, le pagine del manuale e quello che
serve al desktop, anche in Dolphin e Nemo. Non sono firmati (le somme sono in `SHA256SUMS`) e non
aggiungono un repository: per aggiornare si installa il pacchetto nuovo, e la pagina «Controlla
aggiornamenti» di xted dà il comando giusto. Si tolgono con il gestore dei pacchetti (`sudo apt
remove xted`…). Conviene non tenere insieme il pacchetto e l'installazione di `install.sh`.

#### Desktop Linux

Lo script installa anche quello che serve al desktop (GNOME, KDE, XFCE, Cinnamon, MATE…):

- l'icona e la voce **xted** nel menu delle applicazioni (`share/applications/xted.desktop`);
- xted tra le applicazioni di **«Apri con»** dei file di testo (testo, Markdown, C, Python, PHP,
  JavaScript, JSON, YAML…), dove si può scegliere come predefinito; con `XTED_DEFAULT=1` lo
  script lo imposta da sé (`xdg-mime default`);
- la voce **«Apri con xted»** nel menu dei file di Dolphin (KDE) e di Nemo (Cinnamon), se ci sono.

Icona e «Apri con» lanciano `xted --desktop`: se uno xted è già aperto, i file si aprono lì come
nuovi buffer (vedi «Istanza unica» in [Uso](#uso)), senza nessuna finestra in più; se no, si apre
un terminale con xted dentro, nella cartella del primo file. Il terminale è quello di
`terminal = …` nel `config` (per esempio `terminal = kitty` o `terminal = alacritty -e`), oppure
di `$TERMINAL`, oppure `xdg-terminal-exec`, quello del desktop in uso (Ptyxis, Console o GNOME
Terminal su GNOME, Konsole su KDE, xfce4-terminal, mate-terminal), `x-terminal-emulator`, e
infine kitty, Alacritty, foot, WezTerm, Tilix, xterm. `XTED_DESKTOP=0` installa senza tutto
questo; `--uninstall` lo toglie.

Con **Ptyxis, kitty, Alacritty, foot e WezTerm** la finestra così aperta ha l'identità di xted
(`io.github.lejubila.xted`): nella dock o nella barra delle applicazioni sta sotto l'icona di
xted e non sotto quella del terminale, e il clic centrale (o «Nuova finestra») apre un altro
xted. Vale quando il terminale è il predefinito di `xdg-terminal-exec`, quello del desktop o è
indicato col solo nome in `terminal` o `$TERMINAL`; un comando con argomenti si usa com'è
scritto. Con gli altri terminali, e per un xted lanciato da un terminale già aperto, l'icona
resta quella del terminale. Dopo un aggiornamento GNOME può leggere la nuova voce solo alla
sessione successiva.

### Windows

xted gira anche su Windows 10 (1809 o successivo) e Windows 11, come un solo `xted.exe` senza
DLL da installare: in Windows Terminal, in PowerShell o nel Prompt dei comandi. In PowerShell:

```
irm https://github.com/lejubila/xted/releases/latest/download/install.ps1 | iex
```

Lo script scarica l'ultima release, la controlla con `SHA256SUMS` e installa `xted.exe`, `xt.exe`
(lo stesso programma, un collegamento) e il catalogo italiano in `%LOCALAPPDATA%\Programs\xted`,
senza permessi di amministratore, e aggiunge la cartella al `PATH` dell'utente (vale nei
terminali aperti dopo). Rilanciato, aggiorna; per toglierlo:

```
$env:XTED_UNINSTALL = '1'; irm https://github.com/lejubila/xted/releases/latest/download/install.ps1 | iex
```

`$env:XTED_DIR` sceglie un'altra cartella, `$env:XTED_VERSION` una versione precisa. Oppure si
scarica `xted-<versione>-windows-x86_64.zip` (o `-windows-arm64.zip` per Windows su ARM) dalle
release e si estrae dove si vuole (`lang\` accanto a `xted.exe`). Lo script sceglie da solo la
versione ARM64 sui PC con processore ARM, anche da un PowerShell x64 emulato.

Per il desktop lo script installa anche `xtedw.exe`, un piccolo lanciatore senza console con
l'icona, e (tutto in `HKCU`, senza amministratore):

- **xted** nel menu Start;
- xted tra i programmi di **«Apri con»** dei file di testo (`.txt`, `.md`, `.json`, `.py`, `.c`,
  `.php`, `.js`…); come predefinito lo sceglie l'utente («Apri con → Scegli un'altra app → Usa
  sempre», o Impostazioni → App predefinite): Windows non lascia farlo a un programma da solo;
- **«Apri con xted»** nel menu dei file, **«Apri cartella in xted»** in quello delle cartelle e
  **«Apri xted qui»** dentro una cartella (su Windows 11 sotto «Mostra altre opzioni»).

Se uno xted è già aperto, i file vanno lì come nuovi buffer e la sua finestra viene in primo
piano (nella console classica; Windows Terminal la lascia dov'è); se no, `xtedw.exe` apre una
nuova console con xted nella cartella del file. Più file scelti insieme vanno nello stesso xted.
`$env:XTED_DESKTOP = '0'` installa senza tutto questo; la disinstallazione lo toglie.

Con Windows Terminal (il predefinito di Windows 11), sulla barra delle applicazioni c'è l'icona
del terminale, e non si può cambiare. Per avere quella di xted, anche agganciata alla barra, si
installa scegliendo la **console classica** per quello che si apre dal desktop:

```
$env:XTED_CLASSIC = '1'; irm https://github.com/lejubila/xted/releases/latest/download/install.ps1 | iex
```

Menu Start, «Apri con» e «Apri con xted» lanciano allora `xtedw.exe --classic`, che apre xted in
`conhost.exe`: la finestra ha l'identità di xted, l'icona agganciata la riunisce e il clic
centrale (o `Maiusc`+clic) apre un altro xted. Si rinuncia alle schede e all'aspetto di Windows
Terminal (font e colori sono quelli della console classica). La scelta resta negli
aggiornamenti; `$env:XTED_CLASSIC = '0'` torna al terminale predefinito. Un'icona già agganciata
va tolta e rimessa dal menu Start dopo aver cambiato scelta. Un `xted` scritto in un terminale
già aperto non cambia.

Su Windows:

- la configurazione è in `%APPDATA%\xted` (`config`, `syntax\`, `themes\`, `lang\`), la sessione
  in `%LOCALAPPDATA%\xted`; la lingua è quella di Windows (o `LANG`, o `language` nel `config`);
- i comandi (Esegui `Alt+R`, i filtri) passano da `cmd.exe` (o `%COMSPEC%`); il loro output arriva
  in UTF-8 con fine riga LF come su Linux, anche quello dei comandi di `cmd` (dalla code page OEM:
  i caratteri che questa non ha, come `€` nella 850, arrivano come `?`); gli indicatori Git
  richiedono Git for Windows nel `PATH`;
- **non ci sono le espressioni regolari** nella ricerca (`Alt+R` nella barra di ricerca): la
  ricerca semplice, «parola intera» e «maiuscole» restano;
- gli appunti sono quelli di Windows, nella console classica come in Windows Terminal: quello che
  si copia in xted si incolla nelle altre applicazioni, e `Ctrl+V` incolla quello copiato
  altrove; i nomi di file fuori da ASCII richiedono Windows 10 1903 o successivo.

Per compilarlo da Linux serve [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (o un altro
MinGW-w64): `make WIN=1` dà `build/win/xted.exe` (cerca il compilatore in
`~/.local/opt/llvm-mingw/bin`, o `MINGW=cartella/bin/`); `make WIN=1 test` dà `test_core.exe` da
lanciare su Windows. `make WIN=1 ARCH=arm64` compila per Windows su ARM64 (`build/win-arm64`).

### Compilare dai sorgenti

Servono un compilatore C (`gcc` o `clang`) e `make`. Per il binario statico, quello predefinito,
anche musl (`apt install musl-tools`, `dnf install musl-gcc`, `pacman -S musl`); senza musl `make`
compila un binario dinamico e lo dice.

```
make                  # ./xted: statico con musl-gcc (un solo file, gira su ogni Linux), o dinamico
make install          # in /usr/local/bin: xted e il collegamento xt
make install PREFIX=$HOME/.local        # senza permessi di amministratore
man xted                                 # la pagina del manuale (inglese e italiano)
make uninstall
```

`make install` installa anche i cataloghi di lingua (`$PREFIX/share/xted/lang/`) e le pagine
del manuale (`man/xted.1` in inglese, `man/it/xted.1` in italiano, in `$MANDIR`, di norma
`$PREFIX/share/man`). Non sovrascrive un comando `xt` che non sia il suo collegamento a `xted`.

Altre modalità di compilazione:

```
make DYNAMIC=1               # dinamico, col cc del sistema (pacchetti, sviluppo); -O2
make STATIC=1                # statico anche con un altro CC (make STATIC=1 CC=clang)
make CC=clang                # un compilatore indicato si usa così com'è (dinamico, senza STATIC=1)
make SAN=1                   # AddressSanitizer e UBSan, dinamico con gcc, per lo sviluppo
make test                    # test automatici
make smoke                   # prove sull'editor in un vero pseudo-terminale (python3)
make clean
```

Per ARM (Raspberry Pi e gli altri) si compila anche da un PC x86_64, con
[zig](https://ziglang.org/download/) come compilatore incrociato (lo cerca nel `PATH` o in
`~/.local/opt/zig/`, oppure `ZIG=percorso/zig`):

```
make ARCH=aarch64            # build/linux-aarch64/xted, statico; ./xted resta quello del PC
make ARCH=armv7              # Raspberry Pi 2, 3, 4 con un sistema a 32 bit
make ARCH=armv6              # Raspberry Pi 1 e Zero
make ARCH=armv7 test smoke   # i test con quel binario: su x86_64 con qemu-user (apt install qemu-user-binfmt)
```

Su un Raspberry si compila anche direttamente con `make`, come su ogni Linux.

Il codice compila senza warning con `-Wall -Wextra -pedantic`.

## Uso

```
xted [file[:riga[:colonna]] ...]
xted -                    legge il testo da stdin
xted cartella             apre il browser dei file su quella cartella
xted --version            mostra la versione e i crediti (anche -V)
xted --remote file ...    apre i file nello xted già aperto, se ce n'è uno
xted --cat file ...       stampa i file ed esce: Markdown reso, sorgenti colorati ('-': stdin)
xted --view file          mostra il file solo da leggere, come --cat (q esce)
xted --lang nome ...      con --cat e --view: il linguaggio dei file ('text': nessuno)
xted --hex file ...       apre i file in esadecimale (con --cat e --view: come byte)
xted --hex --diff a b     confronta due file in esadecimale, affiancati
```

- `xted --cat README.md` stampa il file impaginato come nell'anteprima (Alt+U): sul terminale
  largo quanto il terminale, con i colori del tema; in una pipe o in un file testo semplice,
  largo `$COLUMNS` (80 senza). Per un file lungo: `xted --cat README.md | less -R`.
- `xted --view README.md` lo mostra a tutto schermo, da leggere: frecce, PgSu/PgGiù, Spazio,
  rotella, `Ctrl+F` cerca, `q` o `Esc` esce; si reimpagina se il terminale cambia dimensione.
  Non tocca sessione, file recenti e recupero.
- Gli altri file sono sorgenti colorati: `xted --cat main.c` stampa il file con i colori del suo
  linguaggio e i tab come spazi sul terminale, e byte per byte in una pipe; `xted --view main.c`
  lo mostra in sola lettura, con numeri di riga e cursore (Shift+frecce seleziona, Ctrl+C
  copia). Il linguaggio si riconosce come nell'editor; da stdin il testo è Markdown se la prima
  riga non dice altro.
- `--lang` sceglie il linguaggio: `git show HEAD:main.c | xted --cat --lang c -`;
  `--lang Markdown` mostra il sorgente di un file Markdown invece di renderlo, `--lang text`
  il testo senza colori.
- `--hex` apre i file nella vista esadecimale; `xted --cat --hex file` stampa i byte come
  `hexdump -C` (con i colori sul terminale), `xted --view --hex file` li mostra da leggere.

- `xted app.c:120` apre il file e porta il cursore alla riga 120 (`:120:5` anche la colonna).
- Senza argomenti riapre i file e la posizione del cursore della sessione precedente di
  quella cartella, con i pannelli e la chat dell'AI se era aperta.
- Più file diventano più buffer, mostrati in tab.
- Per uscire: `Ctrl+Q` (chiede conferma se ci sono file non salvati).
- Se non c'è nulla da riaprire compare una schermata iniziale con nome, versione, crediti e i
  primi tasti da usare, che scompare al primo tasto.
- **Buffer senza nome conservati** (come Notepad++): il testo dei buffer che non hanno un file
  (il documento vuoto di partenza, `Ctrl+N`) viene scritto pochi secondi dopo ogni modifica in
  `~/.local/state/xted/unsaved/` (su Windows `%LOCALAPPDATA%\xted\unsaved\`); uscendo non si
  chiede nulla per loro, e alla riapertura di xted, da qualsiasi cartella, tornano com'erano, con
  il cursore al suo posto (davanti resta il file della riga di comando). Chiudere un buffer
  senza nome con `Ctrl+W` chiede come prima («no» lo scarta davvero); salvarlo con un nome lo
  rende un file normale. Se sono aperti più xted, li tiene il primo; gli altri chiedono come
  sempre. `keep_unsaved = off` nel `config` torna al comportamento di prima.
- **Recupero dopo un crash**: le modifiche non salvate dei file con nome sono copiate al più ogni
  2 secondi in `~/.local/state/xted/recover/` (su Windows `%LOCALAPPDATA%\xted\recover\`);
  un file grande meno spesso, perché la copia non occupi mai più di un ventesimo del tempo. La
  copia sparisce quando salvi, quando l'undo torna al testo salvato e quando esci normalmente; resta se xted
  si chiude senza farlo (crash, terminale chiuso, connessione SSH caduta). Riaprendo il file xted
  chiede «Recupero le modifiche non salvate a «nome»?»: `s` le rimette (un `Ctrl+Z` torna al file
  su disco), `n` scarta la copia, `Esc` la lascia per la volta dopo. All'avvio un messaggio dice
  quante copie sono rimaste e «Recupera file…» (menu File e palette) le elenca: `Invio` apre il
  file, `Canc` scarta la copia. Se lo stesso file è già aperto in un altro xted, aprendolo compare
  un avviso. Si spegne con «Copie per il recupero dopo un crash» nelle Opzioni o `recover = off`
  nel `config`.
- **Nuova versione**: all'avvio, al più una volta al giorno, xted chiede in background a GitHub
  (con `curl`, o `wget`) qual è l'ultima release. Se è più nuova lo dice un messaggio, e nella
  barra di stato resta il segno `↑ 0.22.0`: un clic apre la pagina con le novità e i comandi per
  aggiornare (`install.sh` su Linux e macOS, `install.ps1` su Windows, o quello del pacchetto da
  cui xted è stato installato), come «Controlla
  aggiornamenti» nel menu Guida, che chiede subito. Senza rete non compare nulla. Si spegne con
  «Controllo aggiornamenti all'avvio» (menu Opzioni o palette, da conservare con «Salva le
  impostazioni…») o con `update_check = off` nel `config`.
- **Istanza unica**: il primo xted avviato resta in ascolto (un socket in `$XDG_RUNTIME_DIR`, o
  in `/tmp/xted-<uid>`, cartella solo dell'utente; su Windows una named pipe dell'utente e della
  sessione). `xted --remote file…` gli passa i file, che si aprono lì come nuovi buffer (anche
  `file:riga`, e una cartella apre il browser), e termina subito; se non c'è nessuno, si apre
  come al solito. È quello che usano l'icona e l'«Apri con» del desktop. I file arrivati mentre
  si risponde a un prompt o a una domanda si aprono appena finito. Senza `--remote` ogni xted è
  indipendente come sempre; `single_instance = off` nel `config` fa sì che non si metta in
  ascolto.
- **Barra dei menu** in alto, come nelle applicazioni desktop: File, Modifica, Selezione, Cerca,
  Vista, Strumenti, Markdown (solo in un file Markdown), Opzioni, Guida. Ogni voce mostra la sua
  scorciatoia (quella in uso, anche se cambiata in `[keys]`); le voci che ora non servono sono in
  grigio (Annulla senza nulla da annullare, Interrompi senza un comando in corso, il JSON fuori da
  un file JSON…) e le impostazioni hanno ✓ quando sono attive: cambiandone una il menu resta
  aperto. Accanto a ogni voce ci sono tutti i suoi tasti (`F3 · Alt+N`), meno se lo schermo è
  stretto. Col mouse un clic su un titolo apre il menu (un altro clic lo chiude, un clic fuori pure)
  e un clic su una voce la esegue; si può anche premere sul titolo e rilasciare sulla voce. Da
  tastiera `F10` apre il menu usato per ultimo (all'inizio File), `←`/`→` cambiano menu, `↑`/`↓`
  scelgono, una lettera porta alla voce che inizia così, `Invio` esegue ed `Esc` chiude. Ogni menu
  si riapre, da tastiera o col mouse, sulla voce eseguita per ultima, se ora si può usare. A destra i pulsanti `◄` `►` (indietro e avanti
  nella cronologia dei salti), Salva (in evidenza con modifiche da salvare), Annulla, Ripeti e
  Cerca; in un terminale stretto spariscono per primi i pulsanti, poi i menu in fondo (che
  restano raggiungibili con le frecce), e sotto le 10 righe la barra non c'è. «Barra dei menu»
  nelle Opzioni o `menubar = off` nel `config` la nasconde: `F10` la mostra finché un menu è
  aperto.
- La riga in fondo mostra i tasti utili in quel momento, con le scorciatoie attuali anche se
  cambiate nella configurazione, e col mouse sono pulsanti: un clic fa come il tasto. Scrivendo:
  salva (più chiaro se ci sono modifiche), esci, comandi, guida, cerca, apri, annulla, buffer, file,
  simboli, riga; con del testo selezionato: copia, taglia, commenta, Tab rientra, prossima
  occorrenza; nel popup dei suggerimenti: Tab accetta, ↑ ↓, Esc; in una lista (palette, buffer,
  file): Invio sceglie, ↑ ↓, Esc chiude; in una pagina in sola lettura: chiudi, cerca; in una
  domanda le risposte («y sì», «n no»…) e Esc; in un prompt Invio ed Esc; nella barra di ricerca
  Alt+C, Alt+W, Alt+R, Invio ed Esc; col browser dei file attivo: Invio apri, nuovo file, nuova cartella, rinomina, elimina, chiudi cartella,
  torna al testo, nascondi; con più cursori: prossima occorrenza, tutte, Esc un cursore; in uno
  snippet: Tab campo successivo, Esc; nel ridimensionamento dei pannelli: le frecce ed Esc. In base al
  linguaggio si aggiungono: nel Markdown, dopo salva e apri, grassetto, corsivo, codice, link,
  titolo, elenco e anteprima (con una selezione grassetto, corsivo, codice e link dopo copia e
  taglia), formatta e controlla (JSON), simboli e definizione
  (codice). Quanti ne entrano, per importanza; un messaggio sta a sinistra e i tasti a destra. Se
  non entrano tutti si usano i nomi brevi (`^S`, `M-x`) per mostrarne di più; il pulsante cliccato
  resta in negativo finché non si rilascia. Dove stanno si sceglie con «Barra dei tasti» nella
  palette o con `keybar` nel file `config`: `message` (predefinito) nella riga dei messaggi,
  `line` in una riga a sé sopra, sempre visibile anche con un messaggio, `off` per nasconderli.

Il terminale viene sempre ripristinato all'uscita, anche su SIGTERM, SIGHUP o un arresto
anomalo; l'editor usa lo schermo alternativo, quindi la schermata di prima torna com'era.
Ctrl+C è la scorciatoia per copiare, non interrompe il programma.

## Funzioni

### File e buffer

- **Buffer multipli** con barra dei tab (il simbolo `*` indica le modifiche non salvate).
  `Ctrl+E` apre l'elenco dei buffer con nome e percorso in colonne, filtrabile.
- **Apertura rapida** (`Ctrl+P`): ricerca fuzzy dei file del progetto. L'elenco si apre subito
  e si riempie mentre la cartella viene letta (anche su dischi di rete lenti): si può già
  filtrare e scegliere, e sulla riga del titolo c'è «Caricamento» con un contatore.
- **File recenti** (`Alt+Shift+P`): gli ultimi file aperti, in qualsiasi cartella, dal più
  recente, con il nome e la cartella; `Invio` apre il file dove era il cursore l'ultima volta.
  Non compaiono quello mostrato e quelli che non esistono più. L'elenco (al più 100 file) è in
  `~/.local/state/xted/recent`, condiviso tra gli xted aperti; `recent_files = off` nel `config`
  non lo tiene.
- **Browser dei file** laterale (`Ctrl+B`), con cartelle apribili e chiudibili. Con il browser
  attivo: `Ctrl+N` crea un file vuoto nella cartella selezionata e lo apre, `F7` una nuova
  cartella, `F2` rinomina (anche spostando, con un percorso; i buffer aperti seguono il file),
  `Canc` elimina un file o una cartella vuota dopo una domanda (il buffer di un file eliminato
  resta, come non salvato). Rilegge le cartelle quando viene mostrato e quando la finestra del
  terminale torna in primo piano, tenendo aperte quelle che lo erano. Un nome più largo della
  colonna perde la parte centrale (`un_nome_di_f…browser.php`: restano l'inizio e l'estensione) e,
  quando lo si sceglie, compare intero nella riga dei messaggi; le cartelle annidate rientrano di
  una colonna per livello.
- **Split** orizzontali e verticali; i bordi si ridimensionano con il mouse o con la modalità
  ridimensionamento (`Alt+E`). Il pannello nuovo (`Alt+\`, `Alt+-`) ha un buffer vuoto suo, dove
  si apre il file che si sceglie; chiudere un buffer (`Ctrl+W`) lascia nel suo pannello un buffer
  vuoto, e chiudere un pannello (`Alt+Q`) chiude anche il suo buffer vuoto.
- **Salvataggio** atomico (file temporaneo e `rename`) che conserva i permessi; salva, salva
  con nome, salva tutto.
- **Protezioni**: conferma prima di chiudere file non salvati, avviso se il file è cambiato
  su disco, file in sola lettura gestiti, avviso sui file binari.
- **Fine riga**: rileva e conserva LF o CRLF, e l'assenza del newline finale.
- **Sovrascrittura** (`Ins`, «Modalità sovrascrittura» nella palette): i caratteri digitati
  prendono il posto di quelli sotto il cursore (a fine riga si aggiungono), senza coppie
  automatiche; incolla, Tab e completamento inseriscono sempre. La barra di stato mostra `SOV` e il
  cursore diventa sottolineato. Vale per la sessione.
- **Numeri di riga** (`Alt+G`, «Numeri di riga» nella palette, `line_numbers = on`): in un margine
  a sinistra, larghi quanto l'ultima riga (3 cifre almeno), con il numero della riga del cursore
  in evidenza; un clic su un numero seleziona la riga, trascinando si selezionano più righe
  intere (Shift+clic estende la selezione). Spariscono nei pannelli troppo stretti e non ci sono
  nelle pagine come la guida o l'anteprima.
- **Caratteri invisibili** (`Alt+J`, «Mostra caratteri invisibili», `show_invisibles = on`): il fine
  riga come `↵` (LF) o `¶` (CRLF), nessun segno sull'ultima riga se il file non finisce con un
  a-capo; i tab come `→` e gli spazi in fondo alla riga come `·`. Con `glyphs = windows` il fine
  riga LF è `¬`, con `glyphs = ascii` i segni sono `$` `<` `>` `.`. Le due opzioni valgono per
  tutti i file aperti; nel `config` si possono dare anche per linguaggio (`[Python]`…, `[Text]`
  per i file senza linguaggio).
- **A capo visivo** (`Alt+Shift+Z`, «A capo delle righe lunghe» nella palette, `wrap = on`): una
  riga più larga del pannello continua nelle righe sotto, andando a capo dopo uno spazio (una
  parola più larga del pannello si spezza); le righe che continuano rientrano come la riga e, in
  un elenco o una citazione (`- `, `1. `, `> `), sotto il testo della voce. Su e Giù si muovono
  per righe dello schermo, Home e Fine restano sulla riga intera; il testo non cambia. È attivo
  per Markdown e per i file senza linguaggio, spento per il codice; `wrap =` nella sezione del
  linguaggio lo cambia, il comando vale per il documento e «Salva le impostazioni…» lo scrive.
- **Codifica**: il testo è UTF-8; si aprono come testo e si salvano nella loro codifica, che la
  barra di stato mostra:
  - i file UTF-16 (LE e BE) e UTF-8 con BOM, riconosciuti dal BOM (su Windows: `desktop.ini`, i
    file `.reg`, il Blocco note); un UTF-16 non valido resta com'è;
  - i file che non sono UTF-8 valido, come Windows-1252 (i `.bat` e i `.ps1` vecchi, i testi
    di Windows in italiano): ogni byte torna nel file com'era;
  - ISO-8859-1 (Latin-1), quando lo dice `charset` di `.editorconfig` o lo si sceglie.
  «Riapri con la codifica…» rilegge il file in un'altra codifica, quando il rilevamento sbaglia;
  «Salva con la codifica…» (anche con un clic sulla codifica nella barra di stato) lo converte e
  lo salva. Se la codifica non può scrivere un carattere (un'emoji in Windows-1252), il
  salvataggio chiede se salvare in UTF-8.
- **Editor esadecimale** (`Alt+Shift+H`, menu Visualizza): mostra il file come byte, con
  offset, cifre esadecimali e gli stessi byte come testo; lo stesso tasto torna al testo (se ci
  sono modifiche chiede prima di salvarle). Si scrivono le cifre (due per byte) o, dopo `Tab`, i
  caratteri; `Ins` passa tra sovrascrittura e inserimento, `Canc` e `Backspace` tolgono byte,
  Shift+frecce seleziona, `Ctrl+Z`/`Ctrl+Y` annullano e ripetono. `Ctrl+G` va a un offset
  (`0x1A0`, `416`, `+16`, `-16`), `Ctrl+F` cerca byte (`de ad be ef`) o un testo (`"PNG"`),
  `F3` il successivo; `Ctrl+C` copia la selezione come cifre (`de ad`) o, dalla colonna del
  testo, come testo, `Ctrl+V` incolla allo stesso modo. I byte cambiati e non salvati sono
  evidenziati; la barra di stato mostra l'offset e il valore sotto il cursore (u8, u16, u32,
  little e big endian). `Ctrl+S` scrive i byte esatti. I file oltre 64 MB si aprono in sola
  lettura. Aprendo un file con byte NUL il messaggio ricorda il tasto. La sessione ricorda i
  file aperti in esadecimale e il recupero dopo un crash ne conserva i byte.
  «Confronta con…» (menu Visualizza) mette accanto un altro file, tutti e due in esadecimale:
  byte diversi evidenziati, pannelli che scorrono insieme, il numero delle differenze nella
  barra di stato, `F8`/`Shift+F8` alla successiva e alla precedente; «Elenco delle differenze»
  le elenca in un pannello sotto (Invio ci va). Da riga di comando: `xted --hex --diff a b`.
- **Immagini**: PNG, JPEG, GIF, BMP, ICO e PNM si aprono come immagini, disegnate a colori con
  mezzi blocchi (funziona in ogni terminale con i colori, anche PuTTY e via SSH). `+` e `-`
  cambiano lo zoom, `0` adatta al pannello, `1` mostra un pixel per mezza cella, frecce, rotella
  e trascinamento scorrono, `PgSu`/`PgGiù` passano alle altre immagini della cartella, `Tab`
  accende e spegne la scacchiera sotto la trasparenza. Il browser dei file mostra l'immagine su
  cui si trova, Invio la apre. `xted --view foto.jpg` la mostra a tutto schermo, `xted --cat
  foto.jpg` la stampa nel terminale. Nei terminali con un protocollo grafico (kitty, WezTerm,
  foot, Konsole, xterm con Sixel, iTerm2, Windows Terminal 1.22+) l'immagine usa i pixel veri:
  xted lo chiede al terminale la prima volta; `images = blocks` (o il comando «Immagini»)
  torna ai mezzi blocchi.
- **UTF-8 completo**, con larghezza corretta dei caratteri larghi (CJK, emoji).
- **Sessione** per cartella (file aperti e cursore, pannelli, la chat dell'AI se aperta: il suo
  testo e la conversazione, che prosegue), in `$XDG_STATE_HOME/xted/sessions/`.

### Editing

- **Movimento**: frecce, Home/End (con "smart home"), PgUp/PgDn, parola per parola con
  Ctrl+frecce, inizio e fine del file.
- **Selezione**: Shift+movimento, seleziona tutto, seleziona riga o parola.
- **Modalità selezione** (`Ctrl+Spazio` o `F7`), per i terminali dove Shift con le frecce non
  arriva: frecce, Home/Fine e pagine estendono la selezione senza Shift, e valgono i tasti del
  Visual mode di Vim (`h j k l`, `w b e`, `0 ^ $`, `gg G`, `o`, `V` per le righe intere); `y`
  copia, `d`/`x` tagliano, `p` incolla, `Canc` cancella, `Esc` esce. Nella barra di stato compare
  `SEL`.
- **Copia, taglia, incolla** con una cronologia (kill ring): `Alt+V` incolla la voce
  precedente. Copia e taglia lavorano sulla riga intera se non c'è selezione. Con
  `clipboard = on` (predefinito) le copie vanno anche negli appunti del desktop, e `Ctrl+V`
  incolla un testo copiato in un'altra applicazione (se è diverso dall'ultima copia fatta in
  xted, che ricorda anche le righe intere; entra nella cronologia, per `Alt+V`):
  - su Windows con gli appunti di Windows, nella console classica come in Windows Terminal;
  - su Linux in una sessione grafica locale con `wl-copy`/`wl-paste` (Wayland, pacchetto
    `wl-clipboard`) oppure `xclip` o `xsel` (X11, anche Wayland tramite XWayland): se mancano,
    la prima copia dice cosa installare (su Ubuntu e Debian `sudo apt install wl-clipboard`);
  - via SSH, e dove quei programmi non ci sono, le copie usano OSC 52, che arriva agli appunti se
    il terminale lo supporta (Windows Terminal, kitty, WezTerm, foot, Alacritty, Konsole, xterm;
    non quelli basati su VTE, come GNOME Terminal); per incollare resta la scorciatoia del
    terminale (Ctrl+Shift+V), che xted riceve come testo incollato.
- **Storico degli appunti** (`Alt+Shift+V`, anche nel menu Modifica): le ultime 32 copie, la più
  recente in cima, con un'anteprima (gli a-capo come `⏎`) e a destra righe e caratteri; scrivendo
  si filtra. `Invio` incolla la voce scelta, che diventa la più recente (il prossimo `Ctrl+V` la
  incolla di nuovo, e va negli appunti del sistema); `Canc` la toglie dallo storico (una password
  copiata per sbaglio), «Svuota lo storico degli appunti» le toglie tutte. Una copia uguale a una
  voce già presente la riporta in cima. All'apertura c'è anche quello che è stato copiato in
  un'altra applicazione. Lo storico resta in memoria: non viene scritto su disco.
- **Undo/redo** illimitato, con raggruppamento delle modifiche consecutive.
- **Righe**: duplica, elimina, unisci, sposta su e giù (`Alt+frecce`).
- **Parole**: `Ctrl+Backspace` e `Ctrl+Canc` cancellano la parola prima e dopo il cursore (gli
  spazi davanti vanno con lei, i simboli come `->` sono una parola a sé, al bordo della riga le
  righe si uniscono); `Alt+Backspace` fa lo stesso dove il terminale manda lo stesso byte per
  Backspace e Ctrl+Backspace.
- **Maiuscole e minuscole**: `Alt+Shift+U` e `Alt+Shift+L` sulla selezione o sulla parola sotto il
  cursore; «Iniziali maiuscole» (menu Modifica, palette) mette l'iniziale maiuscola a ogni parola.
  Valgono le lettere latine, greche e cirilliche.
- **Indentazione**: Tab e Shift+Tab su una selezione indentano o tolgono un livello;
  autoindent e smart indent (più indentazione dopo `{`, `:` in Python, `(`; meno alla
  chiusura).
- **Coppie automatiche**: scrivendo `(`, `[`, `{`, `"`, `'` si inserisce anche la chiusura;
  la chiusura già presente si scavalca, Backspace in una coppia vuota le toglie entrambe,
  una selezione viene racchiusa, Invio tra `{}` mette la graffa su una riga propria.
  Non agisce in stringhe e commenti.
- **Commento** su riga o selezione, in base al linguaggio (`Alt+/`).
- **Multi-cursore**: `Ctrl+D` aggiunge la prossima occorrenza della parola, `Alt+D` tutte,
  `Alt+Shift+Su/Giù` un cursore sopra o sotto, `Alt+clic` un cursore dove si clicca.
- **Filtro**: `Alt+K` passa la selezione a un comando esterno e la sostituisce con l'output
  (`sort`, un formattatore, …). Il comando si sceglie da una lista o si scrive (la prima riga è
  «Filtra con: …» con quello che si scrive); vedi sotto, «Comandi salvati».
- **Formattazione al salvataggio** (chiave `format`, spenta finché non la si scrive): prima di
  scrivere, Ctrl+S passa il testo a un formattatore esterno e salva quello che restituisce;
  Ctrl+Z riporta il testo di prima. `format = auto` usa quello che il progetto dichiara con i suoi
  file di configurazione, cercati dalla cartella del file fino a quella con `.git`:

  | Linguaggio | Se il progetto ha… | Usa |
  |---|---|---|
  | PHP | `pint.json` o `vendor/bin/pint` | `pint -q %t` |
  | PHP | `.php-cs-fixer.php` o `.php-cs-fixer.dist.php` | `php-cs-fixer fix --quiet %t` |
  | Python | `[tool.black]` in `pyproject.toml` | `black -q -` |
  | Python | `[tool.ruff]`, `ruff.toml` | `ruff format --stdin-filename %f -` |
  | JS, TS, CSS, JSON, Markdown, YAML, HTML | `.prettierrc*`, `prettier.config.*`, `"prettier"` in `package.json` | `prettier --stdin-filepath %f` |
  | C, C++ | `.clang-format` | `clang-format --assume-filename=%f` |
  | Go | sempre | `gofmt` |
  | Rust | `Cargo.toml` (con la sua `edition`) | `rustfmt --emit stdout` |

  Il programma di `vendor/bin` o `node_modules/.bin` del progetto vince su quello del `PATH`, e
  gira nella cartella dove è stato trovato il file di configurazione. Altrimenti `format = ` dà
  un comando (nella sezione del linguaggio, anche nel `.xted` del progetto): riceve il testo su
  stdin e lo restituisce su stdout; `%f` è il percorso del file, `%t` un file temporaneo accanto
  a esso che il programma riscrive (per gli strumenti che lavorano solo sui file), `%%` un `%`;
  `format = off` lo spegne per un linguaggio. Se il formattatore manca, fallisce o impiega più di
  10 secondi, il file viene salvato così com'è e la riga dei messaggi dice perché. «Formatta il
  documento» (`Alt+Shift+F`) formatta senza salvare e dice quale formattatore ha usato; «Salva
  senza formattare» salva una volta saltandolo. Per phpcbf, che esce con 1 quando ha corretto
  qualcosa: `format = phpcbf -q - ; test $? -le 1`. «Formattatore…» sceglie il formattatore del
  linguaggio del documento: `auto` (con quello che trova ora), `off`, quelli noti (pint,
  php-cs-fixer, black, ruff, prettier, clang-format, rustfmt, gofmt, shfmt, stylua) o un altro
  comando (`Ctrl+E` cambia quello scelto); vale subito e «Salva le impostazioni…» lo scrive come
  `format`. Se manca un formattatore, `Alt+Shift+F` apre questa lista e formatta dopo la scelta.
- **Folding** di blocchi (`Alt+Z`), per parentesi o per indentazione.
- **Bracketed paste**: l'incollato dal terminale non viene interpretato come tasti.
- **Indentazione per file**: rileva se il file usa tabulatori o N spazi; si può cambiare con
  la palette («Indentazione: tabulatore / 2 / 4 / 8 spazi») e convertire.
- **EditorConfig**: legge `.editorconfig` (`indent_style`, `indent_size`, `tab_width`,
  `trim_trailing_whitespace`, `insert_final_newline`, `charset`: `utf-8`, `utf-8-bom`, `latin1`,
  `utf-16le`, `utf-16be`, che vale se il file non ha un BOM).

### Ricerca

- **Cerca** (`Ctrl+F`): incrementale, evidenzia tutte le occorrenze mentre si digita.
  Sulla riga della barra compaiono i tasti utili (le opzioni attive in grassetto, poi `Invio` ed `Esc`, in forma più corta se lo schermo è stretto). Opzioni con `Alt+C` (maiuscole/minuscole), `Alt+W` (parola intera) e `Alt+R` (espressione
  regolare POSIX ERE, con gruppi di cattura nella sostituzione). `F3` e `Shift+F3` (o
  `Alt+N` e `Alt+P`) passano all'occorrenza successiva e precedente.
- **Sostituisci** (`Ctrl+R`): con conferma per ogni occorrenza («s = sì, n = no, t = tutte,
  Esc = fine»), anche limitata alla selezione.
- **Cerca nei file** (`Alt+F`): elenco di risultati navigabile.
- **Vai alla riga** (`Ctrl+G`) e alla colonna.
- **Inizio e fine del file** (`Ctrl+Home`, `Ctrl+Fine`; con `Maiusc` selezionano): sono anche
  comandi del menu Cerca e della palette, rimappabili in `[keys]` (`file_start`, `file_end`) per
  un terminale che non distingue `Ctrl+Home` da `Home`, come PuTTY. Lo stesso vale per «Inizio
  della riga» e «Fine della riga» (`Home`, `Fine`; `line_start`, `line_end`), anche loro nel menu
  Cerca, e per «Seleziona fino a inizio riga» e «Seleziona fino a fine riga» (`Shift+Home`,
  `Shift+Fine`; `select_home`, `select_end`), nel menu Selezione. Con più cursori valgono per
  ognuno.
- **Cronologia dei salti**: `Alt+Shift+Sinistra` torna al punto da cui si è saltato e
  `Alt+Shift+Destra` va di nuovo avanti, come in un browser. Sono salti Ctrl+T, F12, Ctrl+G,
  Ctrl+Home e Ctrl+Fine, una ricerca che finisce altrove, F3, i risultati di «Cerca nei file»,
  F8, la parentesi corrispondente e il passaggio a un altro file; frecce, pagine e clic nel testo
  no. Al più 100 posti, per la sessione.
- **Vai al simbolo** (`Ctrl+T`): elenco filtrabile di classi, funzioni, metodi, proprietà e
  costanti del file, con tipo, nome, parametri e riga in colonne; Invio porta il cursore sul
  nome. Parte dalla definizione sopra il cursore.
- **Vai alla definizione** (`F12` o `Ctrl+clic` sul nome): apre il file, anche se non è aperto,
  e porta il cursore sul nome della funzione, del metodo, della classe o della costante. Usa
  l'indice dei simboli: un metodo si cerca nella classe dell'oggetto (`$u->save()`,
  `self.stop()`, `b.open()`) e nelle sue classi base; su una variabile si va alla classe
  dell'istanza; in C si preferisce il corpo nel `.c` accanto all'header al prototipo. Con più
  definizioni si sceglie da un elenco; per la libreria standard lo dice. Se l'indice non trova
  nulla usa il file `tags` di ctags, se presente. È un salto: `Alt+Shift+Sinistra` torna indietro.
- **Parentesi corrispondente**: evidenziata, e `Alt+M` salta all'altra.

### Programmazione

- **Evidenziazione della sintassi** con un motore a regole: C/C++, Python, JavaScript,
  TypeScript, Shell, Markdown, PHP, HTML, PHP/HTML, XML, CSS, JSON, YAML, TOML, SQL, Go,
  Rust, Java, C#, Ruby, Makefile, Dockerfile, Diff, Dotenv, Lua, Kotlin, Swift, Perl, INI (anche
  `.cfg`, `.desktop`, le unità di systemd, `.gitconfig`, `.editorconfig`), Batch (`.bat`, `.cmd`) e
  PowerShell (`.ps1`, `.psm1`, `.psd1`). Il linguaggio si riconosce da estensione, nome del file e shebang.
  Le variabili scritte dentro le stringhe hanno il loro colore: `"$HOME ${x} $(cmd)"` in Shell,
  PowerShell, PHP (anche `{$x}`), Perl, Makefile, Dockerfile e Dotenv; `$x` e `${x}` in Kotlin;
  `\(x)` in Swift; `${x}` nei template di
  JavaScript/TypeScript; `{x}` nelle f-string di Python e nelle stringhe `$"…"` di C#; `#{x}` in
  Ruby; `%x%`, `%1`, `%~dp0`, `%%i` e `!x!` in Batch (anche fuori dalle stringhe). Il codice
  dentro `${…}` (JavaScript/TypeScript, Kotlin), `{…}`, `#{…}`, `\(…)` e `$(…)` (Shell, PowerShell)
  è colorato come il resto del linguaggio, e le sue virgolette non chiudono la stringa
  (`"${m["k"]}"`, `"$(echo "a b")"`). In Batch i
  commenti sono `rem` (in ogni maiuscola) e `::`, le etichette `:nome` sono elencate da Ctrl+T;
  in PowerShell sono colorati i cmdlet (`Get-ChildItem`), gli operatori (`-eq`, `-like`), i
  parametri (`-Recurse`), i commenti `<# … #>` e le here-string `@" … "@`. I file `.env`, `.env.local`, `.env.example`, `.env.production`
  (ogni `.env.*`), `*.env` e `.flaskenv` sono Dotenv: nomi delle variabili colorati (anche dopo
  `export`), commenti `#` a inizio riga (un `#` in un valore ne fa parte), valori tra virgolette anche
  su più righe, `${VAR}` e `$VAR`; Ctrl+T elenca le variabili.
  Nei file YAML (`.yml`, `.yaml`) sono colorate le chiavi (anche degli elementi di lista `- nome:`,
  tra virgolette o col trattino come `runs-on:`, ma non un URL), i commenti `#` solo a inizio riga o
  dopo uno spazio, le ancore `&base`, i riferimenti `*base` e i tag `!!str` `!Ref`, i trattini delle
  liste, e i blocchi di testo `chiave: |` e `chiave: >` finché le righe sono più indentate della
  chiave; Ctrl+T elenca le chiavi.
  Per i file Markdown, `Alt+U` (o «Anteprima Markdown» nella palette) apre accanto al documento la
  sua anteprima resa: titoli in grassetto e sottolineati, grassetto, corsivo, codice e barrato con lo
  stile vero e senza i simboli, link sottolineati con l'indirizzo, liste con `•` e caselle `☐` `☑`,
  citazioni con la barra, blocchi di codice su sfondo diverso e colorati col loro linguaggio
  (` ```c `, ` ```python `…), tabelle con le colonne allineate, righe orizzontali, al posto delle
  immagini il loro testo. L'anteprima si aggiorna mentre si scrive, va a capo alla larghezza del
  pannello e segue la parte del documento dov'è il cursore; è in sola lettura e si chiude con
  `Alt+U` o insieme al documento. Con «Caratteri grafici: ascii» usa `*`, `|`, `-`, `[x]`.
  Nei file JSON le chiavi hanno un colore diverso dai valori, le parentesi `{ } [ ]` sono colorate e
  Ctrl+T elenca le chiavi a ogni livello. Nella palette: «Controlla JSON» porta il cursore sul primo
  errore e dice cos'è («JSON: riga 12, colonna 5: manca una virgola»); «Formatta JSON» riscrive il
  documento una chiave per riga, con l'indentazione del file (spazi o tab, larghezza; JSON e YAML
  senza altre indicazioni usano 2 spazi); «Compatta
  JSON» lo mette su una riga; tutto in un solo passo di annullamento. Al salvataggio un JSON non
  valido viene salvato lo stesso, ma la barra dice dov'è l'errore. I commenti `//` e `/* */` sono
  accettati (formattare li perderebbe: in quel caso non si riscrive nulla); una virgola prima di `}`
  o `]` solo nei `.jsonc`, `.json5`, `tsconfig*.json`, `jsconfig*.json`, `devcontainer.json` e nei
  file di `.vscode/`.
- **Variabili d'ambiente nell'autosuggest**: dove un programma legge una variabile si propongono
  quelle dei file `.env`, `.env.local`, `.env.example`, … della cartella del file e di quelle sopra
  fino alla radice del progetto, ognuna col nome del file da cui viene (il valore non si mostra):
  PHP `env('`, `getenv('`, `$_ENV['`, `$_SERVER['`, `Env::get('`; JavaScript/TypeScript `process.env.`,
  `process.env['`, `import.meta.env.`, `Bun.env.`, `Deno.env.get('`; Python `os.environ['`,
  `os.environ.get('`, `os.getenv('`; Go `os.Getenv("`, `os.LookupEnv("`; Rust `env::var("`, `env!("`;
  Java `System.getenv("`; C# `Environment.GetEnvironmentVariable("`; C `getenv("`; Ruby `ENV['`,
  `ENV.fetch('`; Shell, Dockerfile e gli stessi `.env` dopo `$` e `${`. Costrutti multiriga (commenti, stringhe, heredoc) e
  linguaggi incorporati (JS e CSS in HTML, HTML in PHP) sono gestiti.
- **Autosuggest**: popup con membri dopo `->`, `::` e `.`, simboli del file, dei file inclusi
  e della libreria standard (PHP, C, C++, Python, JavaScript/TypeScript, Go, Rust, Java, C#), parole degli altri
  buffer, parole chiave e snippet. Ogni riga mostra la firma completa con i parametri e una
  lettera per il tipo (`f` funzione, `c` classe, `m` metodo, `p` attributo, `k` costante,
  `v` variabile locale). Dentro una chiamata hanno la precedenza le variabili locali e i
  parametri; nella dichiarazione di un parametro si propongono i tipi; la firma della
  funzione e il parametro corrente compaiono nella barra di stato.
  Confermando una funzione si inserisce la chiamata con gli argomenti come segnaposti.
  - `Tab` accetta (dentro uno snippet solo dopo aver scelto con le frecce), `Invio` sceglie
    la voce evidenziata (la prima se non ci si è mossi) e non va a capo, `Esc` chiude.
  - In Go, scegliendo un membro dopo il pacchetto (`fmt.Println`, `http.Get`) o il pacchetto stesso si
    aggiunge `"fmt"` (o `"net/http"`) nel blocco `import ( … )` in ordine; un `import "os"` su una riga
    diventa un blocco, e senza import si scrive `import "fmt"` dopo `package`. I metodi con ricevitore
    (`func (s *Server) Start()`) sono metodi di `Server`, anche se scritti in un altro file.
    Sono visibili senza import i nomi degli altri file `.go` della stessa cartella con lo stesso
    `package` (i `_test.go` solo da un test). Dopo il nome di un pacchetto del modulo (`store.`, dove
    c'è un `go.mod` sopra il file) si propongono i suoi nomi esportati e si aggiunge
    `import "example.com/app/store"` (il `module` di `go.mod` più la cartella). Come fa goimports, nel
    blocco la libreria standard sta nel primo gruppo e i moduli esterni in un gruppo dopo una riga vuota.
    Un pacchetto importato con un altro nome (`m "example.com/app/store"`, `f "fmt"`) dà i suoi membri
    dopo `m.` e `f.`.
  - In Rust, scegliendo un tipo o un modulo fuori dal prelude (`HashMap`, `HashMap::new`, `fs::read`)
    si aggiunge `use std::collections::HashMap;` (o `use std::fs;`) tra gli `use` in ordine, oppure
    dopo i commenti `//!` e gli attributi `#![…]`; un `use std::collections::{HashMap, …}` conta già.
    I metodi dei blocchi `impl Tipo` e `impl Trait for Tipo` sono metodi del tipo.
    Nei file di `src/` di un crate (con `Cargo.toml`) si propongono anche gli item `pub` degli altri
    moduli (`src/net/http.rs`, `src/net/http/mod.rs`) e quelli di `lib.rs` (anche i `pub use`), e si
    aggiunge `use crate::net::http::fetch;`. Da un programma (`src/bin/…`, o `src/main.rs` accanto a
    `lib.rs`) i suoi moduli sono `crate::…` e la libreria si raggiunge col nome del pacchetto
    (`use bat::output::OutputType;`), solo attraverso i `pub mod` e i `pub use` di `lib.rs`.
    Un file che nessun `mod` dichiara (in `lib.rs`/`main.rs` o nel modulo padre) non fa parte del crate
    e non si propone; `pub(crate)`, `pub(super)` contano come `pub`.
    Gli `use` seguono rustfmt: gruppi `std`/`core`, altri crate, `crate`/`self`/`super`, in ordine
    (i moduli prima dei tipi); le graffe di un `use` del modulo o di uno sopra accolgono il resto del
    percorso in ordine, su una riga (`use crate::net::{A, B};`) o una voce per riga
    (`use bat::{`↵`config::Config,`↵`line_range::LineRange,`↵…`};`); gli attributi `#[cfg(…)]` restano col
    loro `use`, e un nome già presente in graffe annidate (`use crate::{app::App, …}`) non si aggiunge di
    nuovo. Senza `use`, si scrive dopo le `mod …;`.
  - In Java, scegliendo una classe fuori da `java.lang` (`ArrayList`, `Collections.sort`, `Files.readString`)
    si aggiunge `import java.util.ArrayList;` in ordine nel gruppo degli import che cominciano allo stesso
    modo (`java.`, `org.`, `com.`), oppure in un gruppo nuovo dopo gli altri o dopo `package`; un
    `import java.util.*;` o una classe con lo stesso nome importata da un altro package contano già.
    Le classi dello stesso package (la stessa cartella) si vedono senza import; le classi pubbliche
    degli altri package del progetto si propongono con il loro import (`com.acme.util.TextUtils`), quelle
    di `src/test/` solo dai test. In una build a più moduli (Maven o Gradle) si propongono solo le classi
    dei moduli da cui dipende quello del file, anche indirettamente: in Maven gli `<artifactId>` delle
    `<dependencies>` del modulo e dei pom padre (non quelli di `<dependencyManagement>` né dei plugin), in
    Gradle `project(':core')`, `project(path: ':core')`, `projects.core` (`projects.myLib` per `my-lib`)
    e quelli del build della radice (`subprojects { }`), con i nomi dati in `settings.gradle` alle
    cartelle (`project(':core').projectDir = file('libs/engine')`); le dipendenze di test
    (`<scope>test</scope>`, `testImplementation`) valgono solo nei test. Si leggono fino a 4000 file Java,
    un po' alla volta mentre si scrive. La radice del progetto è il repository Git o, senza, la
    cartella di `settings.gradle`, `pom.xml` o `build.gradle` più esterna. Dopo il nome di un enum si
    propongono le sue costanti (`Color.RED`); `import static java.lang.Math.max;` (o `Classe.*`) rende
    il membro suggeribile senza la classe.
  - In C#, scegliendo un tipo (`Regex`, `Regex.IsMatch`, `StringBuilder`) si aggiunge `using
    System.Text.RegularExpressions;` in ordine con i `System` per primi, nel blocco di `using` che ha già
    lo stesso primo segmento (anche dentro `namespace X { }`, con la sua indentazione). Non si aggiunge
    se il progetto lo dà già: gli using impliciti del `.csproj` o di `Directory.Build.props`
    (`<ImplicitUsings>enable</ImplicitUsings>`: `System`, `System.IO`, `System.Linq`,
    `System.Collections.Generic`, …), i suoi `<Using Include="…"/>`, i `global using` dei file
    `*Using*.cs` del progetto, o il namespace del file e quelli che lo contengono. I tipi degli altri
    namespace del progetto si propongono col loro `using`; da un altro progetto solo quelli `public` e
    solo se raggiungibili coi `<ProjectReference>`. La radice è il repository Git o la cartella della
    `.sln`. Le costanti degli `enum` sono loro membri.
  - In PHP, scegliendo un metodo o una costante dopo `Nome::` (`Route::get`, `User::find`) si aggiunge
    `use` della classe se manca (alias di `config/app.php`, poi le classi del progetto e di `vendor`).
    Con Composer, le funzioni e costanti dei file di `"autoload": {"files"}` vengono proposte, e per
    quelle in un namespace si aggiunge `use function Ns\fn;` o `use const Ns\C;` (dopo i `use` delle classi,
    come vuole PSR-12). Senza Composer, le funzioni, le classi e le costanti degli altri file `.php` del
    progetto (senza namespace) aggiungono `require_once __DIR__ . '/lib/utils.php';`.
  - In PHP, dopo `use`, propone le classi del progetto (classmap e PSR-4 di Composer, alias
    di `config/app.php`) e aggiunge l'istruzione `use` in ordine; i metodi dichiarati in
    `@method` (facade di Laravel) sono riconosciuti.
  - Dopo una facade (`Auth::`, `Flash::`, `File::`) si propongono i metodi della classe a cui rimanda:
    quella dei suoi `@see`, o, senza `@see` (le facade di October), quella del commento
    `Resolves to: - Ns\Classe` o quella restituita da `getFacadeAccessor()` (`Classe::class`). Gli alias
    si leggono da `config/app.php` e dai file che include con `base_path()` (`modules/system/aliases.php`
    di October), anche nella forma `'Nome' => 'Ns\Classe'`; una classe base scritta con un alias
    (`use Illuminate\Filesystem\Filesystem as FilesystemBase;`) porta i suoi metodi.
  - In C e C++, scegliendo un simbolo della libreria standard (`strlen`, `malloc`, `FILE`, `INT_MAX`, `uint32_t`,
    `O_RDONLY`, …, e in C++ `vector`, `sort`, `make_unique`, …) l'editor aggiunge anche `#include <string.h>`
    (o `<vector>`, `<algorithm>`, `<memory>`, `<cstdio>`, l'header giusto) se manca, e se non c'è già
    l'header equivalente (`<cstdio>` o `<stdio.h>`) né `<bits/stdc++.h>`: tra gli
    `#include <…>` esistenti in ordine, prima di quelli locali `"…"`, oppure in cima al file dopo i
    commenti e l'include guard. Un solo Annulla toglie sia l'include sia il testo inserito.
  - In C e C++ si propongono anche le funzioni, i tipi, le macro e le variabili degli header del
    progetto che il file non include ancora (la cartella del progetto è quella con `.git`); scegliendone
    uno si aggiunge `#include "buffer.h"`, scritto come gli include che il file ha già o relativo alla sua
    cartella (`"../src/buffer.h"`), tra gli include locali in ordine o dopo quelli di sistema. Gli header
    si leggono a poco a poco (al massimo 400) e si rileggono quando cambiano.
  - In Python, scegliendo un modulo della libreria standard (`os`, `json`, `pathlib`, …), una sua
    classe (`Path`, `OrderedDict`, `deque`, …) o un membro dopo il nome del modulo (`os.getcwd`)
    l'editor aggiunge `import os` o `from pathlib import Path` se manca. L'import va nel primo blocco di
    import in ordine alfabetico (gli `import x` prima dei `from x import`); un `from modulo import a, b`
    già presente diventa `from modulo import a, b, Path`; senza import si inserisce dopo i commenti
    iniziali e il docstring. Non fa nulla se il nome è già importato, se il file lo assegna o lo
    definisce (`os = …`), e per i nomi predefiniti (`str`, `ValueError`, …).
  - Sempre in Python si propone anche ciò che definiscono gli altri moduli del progetto (`def`,
    `class` e nomi assegnati al primo livello, esclusi quelli che iniziano con `_` e i file di `venv/`,
    `site-packages/`): scegliendolo si aggiunge `from myapp.utils import slugify` nell'ultimo gruppo di
    import. Il nome del modulo segue i pacchetti (cartelle con `__init__.py`); per un file accanto
    senza pacchetto è il solo nome del file (`from helpers import x`).
  - In JavaScript e TypeScript, scegliendo un modulo di Node (`fs`, `path`, `os`, `http`, `util`,
    `child_process`), una sua classe (`EventEmitter`, `Readable`, …) o un membro dopo il nome del modulo
    (`fs.readFile`) l'editor aggiunge `import fs from 'fs'`, `import { EventEmitter } from 'events'` oppure,
    in un file che usa `require`, `const fs = require('fs')`. Lo stile segue il file: ESM se ha già `import`
    (o per `.ts`, `.mjs`, `.jsx`, o se il `package.json` più vicino ha `"type": "module"`), CJS se ha già
    `require`; apici, punto e virgola e `import * as` come nelle righe esistenti. Un `import { a } from 'mod'`
    su una riga viene esteso (`{ a, b }`). La riga va tra gli import in ordine di modulo, oppure dopo i
    commenti e `'use strict'` se non ce ne sono. Niente se il nome è già importato o dichiarato nel file.
  - Sempre in JavaScript e TypeScript si propone anche ciò che gli altri file del progetto esportano
    (`export function`, `export class`, `export const`, `interface`, `type`, `enum`, `export { … }`,
    `export default`, e in CommonJS `module.exports = { … }` ed `exports.x =`): scegliendolo si aggiunge
    `import { formatDate } from './util'` (o `import Store from './util'` per l'export predefinito, o
    `const { slugify } = require('./helpers')`), con il percorso relativo senza estensione né `/index`
    (l'estensione resta se il file la usa già negli import relativi). Se il modulo è già importato per
    un altro nome, l'import esistente viene esteso. Gli import dei pacchetti restano prima di quelli
    dei file del progetto.
- **Snippet** con segnaposti navigabili con Tab (`for` → ciclo completo, e così via); ciò che si
  scrive in un campo si ripete dove lo stesso campo è scritto di nuovo. Oltre a quelli incorporati
  ci sono i tuoi e quelli del progetto (vedi [Snippet](#snippet)); nel menu Modifica:
  «Inserisci snippet» (l'elenco, con la descrizione; una selezione diventa `$TM_SELECTED_TEXT`),
  «Snippet dalla selezione», «Modifica gli snippet», «Copia uno snippet incorporato».
- **Esecuzione di comandi** (`Alt+R`, poi `F5` per ripeterlo, `Shift+F5` per interromperlo):
  l'output compare in un pannello `[Output]`. `F8` e `Shift+F8` saltano all'errore
  successivo e precedente (formato `file:riga:colonna` di gcc, tsc, Python).
- **Comandi salvati** (`Alt+R` e `Alt+K`): una lista con in cima «Esegui: …» (o «Filtra con:
  …») con il testo scritto, poi i comandi del progetto (`.xted`), quelli salvati nella
  configurazione dell'utente e gli ultimi 10 usati (in `$XDG_STATE_HOME/xted/commands`).
  `Invio` esegue, `Ctrl+E` modifica il comando prima di eseguirlo, `Ins` lo salva con un nome
  (nella configurazione o nel `.xted` del progetto), `Canc` lo toglie. Nei file sono le sezioni
  `[run]` e `[filters]`, una riga `nome = comando` (senza `#`, che inizia un commento):

  ```
  [run]
  test = make test
  [filters]
  ordina = sort -u
  ```
- **Indicatori Git** nel margine (riga aggiunta, modificata, cancellata), usando il comando
  `git` se presente.
- **Chi ha cambiato la riga** (`Alt+Shift+B`, `git blame`): la riga dei messaggi mostra commit,
  autore, data e oggetto del commit della riga del cursore, per esempio
  `a1b2c3d  Mario Rossi  2026-10-12  Corregge il calcolo`. Conta anche il testo non salvato
  (una riga cambiata è «non ancora in un commit»).
- **Confronto con l'ultimo commit** (`Alt+Shift+D`): le differenze del buffer, anche non salvato,
  da `HEAD`, come diff unificato in un pannello `[Diff]` sotto, con le righe aggiunte e tolte nei
  colori degli indicatori Git. `Invio` o il doppio clic su una riga porta a quella riga nel file;
  il pannello si aggiorna a ogni salvataggio e premendo di nuovo `Alt+Shift+D`. Un file non
  ancora in un commit ha tutte le righe aggiunte.
- **Barra di stato** con nome del file, linguaggio, fine riga, codifica, indentazione
  (`Spazi N` o `Tab N`), riga e colonna; con una chiamata in corso mostra la firma.
  Accanto al nome mostra dove si trova il cursore, «dentro Classe::metodo», con le stesse
  definizioni di Ctrl+T (la funzione o il metodo, fuori da essi la classe); se manca lo spazio
  lascia a destra solo riga e colonna. `current_function = off` nel `config` o il comando
  «Funzione corrente nella barra di stato» della palette la nascondono.

### Mouse

Clic per posizionare il cursore, doppio clic per la parola, triplo clic per la riga,
trascinamento per selezionare, rotella per scorrere, `Alt+clic` per un altro cursore, `Ctrl+clic`
per andare alla definizione del nome, clic sui tab e sulle voci dei pannelli, trascinamento dei bordi degli split e del browser per
ridimensionarli. Si disattiva con `mouse = off` o dalla palette.

## Scorciatoie

Tutte le scorciatoie sono rimappabili (sezione `[keys]` della configurazione) e compaiono
accanto ai comandi nella palette e nei menu. **«Scorciatoie da tastiera…»** (menu Opzioni e
palette) le elenca per comando, con i tasti in uso e «modificato» dove non sono quelli predefiniti;
si cerca per nome o per tasto (`alt+t`, `f10`). `Invio` aspetta il tasto nuovo e lo prende al
posto di quelli del comando, `Ins` lo aggiunge, `Canc` ne toglie uno, `Ctrl+R` rimette i
predefiniti; un tasto già di un altro comando, o che sposta e modifica nel testo (frecce,
`Ctrl+←`, `Canc`…), viene chiesto prima. La prima voce, «Prova un tasto…», dice di ogni tasto
premuto come arriva e cosa fa (se non compare nulla il terminale non lo manda). Ogni modifica è
scritta subito in `[keys]` della configurazione dell'utente, solo dove differisce dai predefiniti
(`ctrl+f9 = toggle_numbers`, `alt+g = none`). Quelle predefinite:

### File e buffer

| Tasto | Comando |
|---|---|
| `Ctrl+S` | Salva |
| `Alt+S` | Salva con nome (`Tab` nel prompt sfoglia le cartelle, vedi sotto) |
| `Alt+A` | Salva tutto |
| `Ctrl+N` | Nuovo buffer vuoto, senza nome: `Ctrl+S` chiede il nome quando lo si salva (nel browser dei file: nuovo file nella cartella selezionata) |
| `Ctrl+O` | Apri file |
| `Ctrl+P` | Apri rapido (ricerca fuzzy nel progetto) |
| `Alt+Shift+P` | File recenti |
| `Ctrl+E` | Elenco dei buffer |
| `Ctrl+W` | Chiudi buffer |
| `Alt+.` · `Ctrl+PgDn` | Buffer successivo |
| `Alt+,` · `Ctrl+PgUp` | Buffer precedente |
| `Alt+1` … `Alt+8` | Il buffer in quella posizione della barra dei tab (ogni tab mostra la sua cifra) |
| `Alt+9` | L'ultimo buffer |
| `Ctrl+B` | Mostra/nascondi il browser dei file |
| `Ins` | Alterna inserimento e sovrascrittura |
| `Alt+G` | Mostra/nascondi i numeri di riga |
| `Alt+J` | Mostra/nascondi i caratteri invisibili (fine riga, tab, spazi finali) |
| `Alt+Shift+Z` | A capo delle righe lunghe sì/no |
| `Ctrl+Q` | Esci |

Nel prompt di «Salva con nome» (anche il primo salvataggio di un file nuovo) `Tab` apre l'elenco
della cartella del percorso scritto: in cima «Salva qui», poi le sottocartelle e i file (in
grigio), i nascosti in fondo. `Invio` entra in una cartella o prende il nome di un file,
`Backspace` sale di una cartella, `Ins` ne crea una e ci entra; scrivendo si filtra, e il testo
scritto è anche un nome nuovo («Salva in …:», la prima riga). Il percorso scelto torna nel prompt,
dove `Invio` salva. Nel menu Visualizza e nella palette le voci `Alt+1`…`Alt+9` sono solo quelle
dei buffer aperti, con il nome del file.

### Pannelli

| Tasto | Comando |
|---|---|
| `Alt+\` | Dividi in verticale |
| `Alt+-` | Dividi in orizzontale |
| `Alt+E` | Ridimensiona i pannelli (con le frecce) |
| `Alt+Q` | Chiudi pannello |
| `Alt+O` · `Alt+Destra` · `Ctrl+Tab` | Pannello successivo |
| `Alt+Sinistra` · `Ctrl+Shift+Tab` | Pannello precedente |

### Cerca e vai

| Tasto | Comando |
|---|---|
| `Ctrl+F` | Cerca |
| `Ctrl+R` | Sostituisci |
| `Alt+F` | Cerca nei file |
| `F3` · `Alt+N` | Occorrenza successiva |
| `Shift+F3` · `Alt+P` | Occorrenza precedente |
| `Ctrl+G` | Vai alla riga |
| `Home` · `Fine` | Inizio (primo carattere non vuoto, poi colonna 0) e fine della riga |
| `Ctrl+Home` · `Ctrl+Fine` | Inizio e fine del file |
| `Ctrl+T` | Vai al simbolo |
| `F12` · `Ctrl+clic` | Vai alla definizione |
| `Alt+M` | Parentesi corrispondente |
| `Alt+Shift+Sinistra` · `Alt+Shift+Destra` | Torna indietro, vai avanti nella cronologia dei salti |

Dentro la barra di ricerca: `Alt+C` maiuscole, `Alt+W` parola intera, `Alt+R` regex, `Esc`
annulla, `Invio` conferma.

Il testo della barra di ricerca, dei prompt (nome del file, vai alla riga…) e della ricerca delle
liste si corregge dove si vuole: frecce, `Ctrl+Sinistra`/`Ctrl+Destra` per parole, `Home`,
`Fine`, `Backspace` e `Canc` (con `Ctrl` una parola); `Ctrl+V` incolla la prima riga degli
appunti, e anche l'incolla del terminale prende la prima riga.

### Modifica

| Tasto | Comando |
|---|---|
| `Ctrl+Z` · `Ctrl+Y` | Annulla · Ripeti |
| `Ctrl+A` | Seleziona tutto |
| `Alt+L` · `Alt+W` | Seleziona riga · parola |
| `Shift+Home` · `Shift+Fine` | Seleziona fino a inizio · fine riga |
| `Ctrl+Spazio` · `F7` | Modalità selezione (per i terminali dove Shift+frecce non arriva) |
| `Ctrl+C` · `Ctrl+X` · `Ctrl+V` | Copia · Taglia · Incolla |
| `Alt+V` | Incolla la voce precedente della cronologia |
| `Alt+Shift+V` | Storico degli appunti |
| `Ctrl+K` | Elimina righe |
| `Ctrl+J` | Unisci righe |
| `Ctrl+Backspace` · `Ctrl+Canc` | Cancella la parola precedente · successiva |
| `Alt+Shift+U` · `Alt+Shift+L` | Maiuscole · minuscole |
| `Alt+Su` · `Alt+Giù` | Sposta la riga in su · in giù |
| `Alt+Y` | Duplica la riga sotto |
| `Alt+/` | Commenta/decommenta |
| `Alt+K` | Filtra la selezione con un comando |
| `Alt+Shift+F` | Formatta il documento (chiave `format`) |
| `Tab` · `Shift+Tab` | Indenta · deindenta |
| `F9` · `Shift+F9` | Registra/ferma una macro · riproducila |

### Cursori e blocchi

| Tasto | Comando |
|---|---|
| `Ctrl+D` | Aggiungi un cursore sulla prossima occorrenza |
| `Alt+D` | Aggiungi cursori su tutte le occorrenze |
| `Alt+Shift+Su` · `Alt+Shift+Giù` | Aggiungi un cursore sopra · sotto |
| `Alt+Z` | Piega/espandi il blocco |

### Esecuzione

| Tasto | Comando |
|---|---|
| `Alt+R` | Esegui un comando di shell |
| `F5` · `Shift+F5` | Ripeti l'ultimo comando · interrompilo |
| `F8` · `Shift+F8` | Errore successivo · precedente |
| `Alt+Shift+B` | Chi ha cambiato questa riga (Git blame) |
| `Alt+Shift+D` | Confronta con l'ultimo commit (Git) |
| `F2` · `Shift+F2` | Modifica con l'AI · chat con l'AI |
| `F4` | Chat dell'AI di lato o sotto (con la chat aperta) |

### Altro

| Tasto | Comando |
|---|---|
| `F1` | Guida: versione e crediti, tutti i comandi con le scorciatoie attuali, i tasti delle liste e della ricerca, i file usati |
| `Alt+X` | Command palette |
| `F10` | Barra dei menu |
| `Alt+T` | Elenco dei temi, con l'anteprima |
| `Ctrl+L` | Ridisegna lo schermo |
| `Alt+Shift+H` | Vista esadecimale del file, e ritorno al testo |

### Markdown

Solo nei file Markdown (fuori lo dicono e non fanno nulla); con una selezione la racchiudono, e se
è già racchiusa tolgono il markup; senza selezione inseriscono la coppia col cursore in mezzo.

| Tasto | Comando |
|---|---|
| `Alt+U` | Anteprima, in un pannello accanto (di nuovo `Alt+U` per chiuderla) |
| `Alt+B` | **Grassetto** `**…**` |
| `Alt+I` | *Corsivo* `*…*` |
| `Alt+C` | `Codice` in linea; su più righe un blocco ` ``` ` (tolto se c'è già) |
| `Ctrl+U` | Link: `[selezione](url)` con `url` selezionato da sovrascrivere; un indirizzo selezionato va tra le parentesi |
| `Alt+Shift+1` … `Alt+Shift+6` | Titolo di livello 1…6 sulle righe |
| `Alt+Shift+0` | Toglie il titolo |

`Alt+Shift+cifra` arriva come Alt e il carattere che Shift+cifra scrive: valgono quelli della
tastiera italiana (`Alt+!`, `Alt+"`, `Alt+£`, `Alt+$`, `Alt+%`, `Alt+&`, `Alt+=`) e quelli della
tastiera US (`Alt+@`, `Alt+#`, `Alt+^`, `Alt+)`).
| `Alt+H` | Elenco puntato `- ` sulle righe, o lo toglie |

Nei file Markdown il popup dei suggerimenti propone anche la sintassi, dal primo carattere:

- a inizio riga: `#` … `######` (titoli), `-`, `*`, `- [ ]`, `1.` (elenchi), `>` (citazione),
  ` ``` ` (blocco di codice), `|` (una tabella con i campi da riempire con Tab), `---`, `[` (link),
  `![` (immagine), ciascuno con quello che è;
- dopo ` ``` ` i nomi dei linguaggi (`python`, `bash`, `json`…);
- in un link, dopo `](`, i file sotto la cartella del documento; dopo `](#` le àncore dei titoli
  del documento, come le fa GitHub (`#installazione-rapida`).

`Invio` su una voce di un elenco (`- `, `* `, `+ `, `1. `, `1) `, `- [ ] `) o su una citazione (`> `)
continua con il segno nella riga nuova (il numero cresce, una casella spuntata torna vuota); su
una voce vuota chiude l'elenco.

Nelle liste (palette, buffer, simboli, apertura rapida): `Su`/`Giù`/`PgSu`/`PgGiù` per
muoversi, `Invio` per scegliere, `Esc` per chiudere, e digitando si filtra.

## Command palette (Alt+X)

Elenca **tutti** i comandi e si filtra digitando una parte del nome. Con la ricerca vuota i
comandi sono divisi in sezioni: prima le **azioni** (File, Buffer e pannelli, Cerca e vai,
Modifica, Cursori e blocchi, Esegui, Altro, Markdown), poi le **impostazioni** che cambiano il
comportamento dell'editor. Ogni riga ha il nome in grassetto, il valore corrente di
un'impostazione (`●` attivo, `○` spento, in evidenza se attivo) e tutte le scorciatoie del
comando, in colonne allineate.

- `Invio` su un'**azione** la esegue e chiude la palette.
- `Invio` su un'**impostazione** la cambia e lascia la palette aperta, con il nuovo valore.
- Riaprendo la palette la selezione torna sull'ultimo comando usato.

Impostazioni disponibili dalla palette: mouse, autosuggest, coppie automatiche, indicatori
Git, appunti di sistema, indentazione (tabulatore, 2, 4, 8 spazi), tema, colori (auto, che mostra
anche cosa ha scelto, per esempio «auto (256)», truecolor, 256, 16, nessuno), caratteri grafici
(unicode, windows o ascii), «Rileva lo stile di
indentazione», e **«Salva le impostazioni…»**, che scrive le scelte fatte nei file di
configurazione (vedi sotto). Altri comandi senza scorciatoia: «Pareggia i pannelli»,
«Duplica riga sopra», «Piega tutto», «Espandi tutto», «Converti l'indentazione in spazi /
tabulatori», «Aggiorna gli indicatori Git».

## Configurazione

L'editor funziona senza alcun file di configurazione. Se vuoi cambiare qualcosa, la cartella
è `$XDG_CONFIG_HOME/xted` oppure `~/.config/xted`:

```
~/.config/xted/
├── config          impostazioni e scorciatoie
├── syntax/         linguaggi aggiuntivi (un file per linguaggio)
├── themes/         temi aggiuntivi (un file per tema)
├── snippets/       snippet tuoi (C.snippets, all.snippets, file di VS Code)
└── lang/           cataloghi di traduzione (un file per lingua)
```

### I colori del terminale

Con `colors = auto` (predefinito) xted sceglie da `COLORTERM` e `TERM`: `COLORTERM=truecolor` o un
terminale noto (kitty, Alacritty, foot, WezTerm, Windows Terminal, `TERM=*-direct`) → 24 bit; `TERM`
della famiglia xterm (`xterm`, `putty`, `screen`, `tmux`, `rxvt`, …) → 256 colori, anche senza
`256color` nel nome; le console come `linux` o `vt100` → 16. In SSH `COLORTERM` di solito non arriva:
con PuTTY o KiTTY (che mandano `TERM=xterm`) si hanno quindi 256 colori; per i 24 bit, che PuTTY
gestisce dalla versione 0.71, basta scegliere «Colori» nella palette (`Alt+X`) e salvarlo, o scrivere
`colors = truecolor` nel file `config` sul server, oppure
`SendEnv COLORTERM` nel client e `AcceptEnv COLORTERM` in `sshd_config`.

I simboli che xted disegna (`▸` `▾` per le cartelle del browser dei file, `│` tra i pannelli, `●` `○`
nella palette) si scelgono con «Caratteri grafici» nella palette o con `glyphs` nel file `config`:
`unicode` (predefinito) quelli appena detti; `windows` `►` `▼` per le cartelle, che tutti i font di
Windows hanno (WGL4), per PuTTY o KiTTY con un font che non ha `▸` `▾` (compaiono come quadratini);
`ascii` `+` `-` `|` `*` `o`. Se con PuTTY i separatori sembrano tratteggiati è il font della sessione
(Window → Appearance → Font): Consolas, Cascadia Mono o DejaVu Sans Mono li disegnano interi, e
Window → Translation deve essere UTF-8.

I tasti con Alt e Ctrl si riconoscono nelle forme di xterm (`ESC [1;3C`), di PuTTY (Alt+freccia come
`ESC ESC [ C`, Ctrl+freccia come `ESC O C`: xted tiene i tasti cursore in modalità normale) e di
rxvt (`ESC O c`, `ESC [ c`).

### Il file `config`

Righe `chiave = valore`, commenti con `#`. Le chiavi prima della prima sezione valgono per
tutti i linguaggi; una sezione `[Linguaggio]` (nome del linguaggio, senza distinguere
maiuscole) le cambia per quel linguaggio; `[keys]` contiene le scorciatoie.

```
# globali
theme = light             # uno dei temi incorporati (dark è il predefinito) o un tema tuo
language = auto           # auto (da LC_ALL, LC_MESSAGES, LANG), en, it, o un codice con catalogo
mouse = on
single_instance = on      # il primo xted riceve i file di xted --remote (icona, «Apri con»)
keep_unsaved = on         # i buffer senza nome conservati tra una sessione e l'altra
recover = on              # copie delle modifiche non salvate, per il recupero dopo un crash
update_check = on         # all'avvio, una volta al giorno, cerca una nuova versione su GitHub
recent_files = on         # l'elenco dei file recenti (Alt+Shift+P)
current_function = on     # «dentro Classe::metodo» nella barra di stato
menubar = on              # la barra dei menu in alto (F10 la apre anche se è spenta)
terminal = kitty          # il terminale dell'icona e di «Apri con» (vuoto: lo sceglie xted)
ai = claude -p            # il programma dell'AI (F2, Shift+F2), o il nome di un modello di [ai]
ai_context = 2000         # righe del file mandate all'AI al massimo, intorno alla selezione
ai_chat = below           # la chat dell'AI sotto il testo (below) o di lato (side, F4)
git = on
clipboard = on            # copie anche negli appunti di sistema (OSC 52)
colors = auto             # auto | truecolor | 256 | 16 | none
glyphs = unicode          # unicode (▸ ▾ │) | windows (► ▼, in tutti i font di Windows) | ascii (+ - |)
keybar = message          # i tasti del contesto: message (nella riga dei messaggi) | line (riga a sé) | off
images = auto             # le immagini: auto (chiede al terminale) | kitty | sixel | iterm | blocks
line_numbers = off        # i numeri di riga (Alt+G)
show_invisibles = off     # fine riga, tab e spazi finali visibili (Alt+J)

# valori per tutti i linguaggi
tab_width = 8
expand_tab = off          # Tab inserisce spazi
indent_width = 4          # spazi di un livello (se manca vale tab_width)
trim_trailing_space = off # al salvataggio
final_newline = keep      # keep | always
autosuggest = on
autopair = on
suggest_min = 2           # lettere scritte prima che compaia il popup (1..10)
wrap = off                # a capo visivo (Alt+Shift+Z); attivo per [Markdown] e [Text]
format = off              # al salvataggio: off | auto | un comando (gofmt, black -q -, pint -q %t)

[Python]
expand_tab = on
indent_width = 4

[Makefile]
expand_tab = off

[keys]
ctrl+shift+d = duplicate_down
alt+j = duplicate_up
alt+y = none              # toglie una scorciatoia
```

I valori sì/no accettano `on`/`off`, `yes`/`no`, `true`/`false`, `1`/`0`. Le chiavi
sconosciute o i valori non validi vengono segnalati all'avvio nella barra dei messaggi.

**Valori predefiniti**: `tab_width = 8`, `expand_tab = off`, `indent_width` come
`tab_width`, `trim_trailing_space = off`, `final_newline = keep`, `autosuggest = on`,
`autopair = on`, `suggest_min = 2`.

Nomi dei tasti: `ctrl+s`, `alt+x`, `shift+f3`, `alt+shift+up`, `alt+left`, `pgdn`, `tab`,
`enter`, …; i nomi dei comandi (`save`, `quick_open`, `symbols`, `toggle_tree`, …) sono gli
id stabili in inglese elencati in `src/commands.c`.

### Il file `.xted` di progetto

Stesso formato del file utente, nella cartella del progetto (o sopra i file). Si usa il più
vicino al file. Le chiavi per linguaggio valgono per i documenti del progetto e battono il
file utente. Le chiavi globali (`theme`, `mouse`, `git`, `clipboard`) valgono per tutta la
sessione e si leggono all'avvio dal `.xted` più vicino al primo file aperto (o alla cartella
corrente).

### `.editorconfig`

Letto dalla cartella del file verso l'alto, fino a un `root = true`. Per i glob supporta `*`,
`**`, `?`, `[]`, `{a,b}` e `{1..3}`. Chiavi usate: `indent_style`, `indent_size`,
`tab_width`, `trim_trailing_whitespace`, `insert_final_newline`.

### Precedenza

Per ogni impostazione di un documento, dal più forte al più debole:

1. un comando dato durante la sessione (dalla palette),
2. il `.xted` del progetto,
3. i valori scritti nel file utente,
4. `.editorconfig`,
5. lo stile rilevato nel testo (tabulatori o N spazi),
6. i valori predefiniti.

### Salvare le impostazioni dalla palette

«Salva le impostazioni…» (`Alt+X`) scrive nei file di configurazione ciò che hai cambiato
con i comandi, senza doverli modificare a mano. Ti chiede **dove** salvare:

- **Utente**: `~/.config/xted/config`, nella sezione globale («tutti i linguaggi») o in
  quella del linguaggio del documento («solo Python»).
- **Progetto**: il `.xted` del progetto (creato nella radice del progetto, riconosciuta da
  `.xted`, `.git`, `composer.json` o `package.json`). Riceve anche tema, mouse, Git e
  appunti.
- **`.editorconfig`**: solo le chiavi di indentazione, nella sezione che corrisponde al file.

Le modifiche degli altri documenti aperti si salvano insieme, in una sezione per linguaggio.
Accanto a ogni destinazione una nota avvisa se verrebbe ignorata da un file più forte («nel
progetto vince il suo .xted», «ignorato: vince il file utente»). I file si modificano riga
per riga, senza perdere commenti e ordine, e si scrivono in modo atomico.

## Lingua dell'interfaccia

I testi dell'editor (messaggi, domande, nomi dei comandi nella palette, errori) sono in
inglese nel codice. La traduzione sta in file esterni, non nel binario: oggi c'è l'italiano,
`lang/it`, nel repository.

- La lingua si sceglie con `language = auto | en | it` nel `config` (o nel `.xted`). Con `auto`
  si legge `LC_ALL`, `LC_MESSAGES` e `LANG` (`it_IT.UTF-8` → italiano); se la lingua non è
  nota o il suo file manca si usa l'inglese, senza errori.
- Dalla palette (`Alt+X`) il comando **Language / Lingua**, tra le impostazioni, passa alla
  lingua successiva. Nella stessa riga compare il file da cui è stata caricata («built in» per
  l'inglese). «Salva le impostazioni…» la salva come chiave `language`.
- Un catalogo è un file di testo chiamato come la lingua (`it`): una riga per testo,
  `testo inglese<TAB>traduzione`, `#` per i commenti, `@name<TAB>Nome della lingua`, e `\n`,
  `\t`, `\\` come escape. Una traduzione con conversioni `printf` (`%s`, `%zu`, …) diverse
  dall'originale viene ignorata.
- I cataloghi si cercano, nell'ordine, in `~/.config/xted/lang/`, in `lang/` e
  `../share/xted/lang/` accanto all'eseguibile, e in `$PREFIX/share/xted/lang/`. `make install`
  li copia lì. Per aggiungere una lingua basta un nuovo file, anche solo in `~/.config/xted/lang/`,
  senza ricompilare.
- `tools/i18n_check.py` confronta i testi del codice con il catalogo e segnala quelli senza
  traduzione o non più usati.

## Temi

`Alt+T` (o «Cambia tema» nella palette) apre l'elenco dei temi: quello evidenziato si vede
subito, `Invio` lo tiene, `Esc` torna a quello di prima. La scelta vale per la sessione: per
conservarla c'è «Salva le impostazioni…», o la chiave `theme` del file di configurazione.

**Editor dei temi**: «Modifica tema…» (menu Vista e palette) apre a destra un pannello con i
colori del tema in uso, e accanto due pagine di esempio: codice PHP (che ha quasi tutte le
classi di sintassi) e, in un pannello sotto, Markdown. Ogni cambiamento si vede subito sul resto dello schermo; il pannello resta invece con i
colori del tema di partenza, così rimane leggibile anche dopo un colore sbagliato.

- `↑` `↓` scelgono la voce; `Invio` apre la **tavolozza** sotto l'elenco (sempre visibile, se
  l'altezza basta): una riga con i colori già usati dal tema, una di grigi e dodici tinte in sei
  luminosità. Le frecce si muovono tra i colori e il resto dello schermo mostra subito quello
  evidenziato; `Invio` lo sceglie, `Esc` torna al colore di prima. Un clic su un colore lo dà
  subito alla voce.
- Per i ritocchi: `←` `→` regolano tonalità, saturazione o luminosità (`Tab` sceglie quale, con
  `Shift` il passo è più grande); `#` scrive il colore come `#rrggbb`, e lo si vede mentre lo si
  scrive.
- `Canc` riporta la voce al colore di partenza, `Ctrl+Z` annulla l'ultima modifica, `Spazio`
  sullo sfondo usa quello del terminale.
- `Ctrl+S` chiede il nome e salva il tema in `~/.config/xted/themes/NOME`, mettendolo in uso
  (un tema incorporato si salva come `NOME-mio`; un nome di xted chiede conferma, perché il tuo
  ne prenderebbe il posto). `Esc` chiude, chiedendo se ci sono modifiche non salvate.
- Barre, tab, selezione e riga di stato non hanno colori propri: vengono da testo e sfondo.

| Tema | Aspetto |
|---|---|
| `dark` | scuro, sullo sfondo del terminale (il predefinito) |
| `light` | chiaro, grigio (`scuro` e `chiaro` si accettano come nomi di questi due) |
| `nord` | scuro, blu-grigio freddo |
| `dracula` | scuro, colori vivaci |
| `gruvbox-dark` | scuro, toni caldi |
| `contrast` | nero con colori netti, per la massima leggibilità |
| `dos-blue` | sfondo blu e barre grigie, come gli editor del DOS (QuickBASIC, EDIT) |
| `gruvbox-light` | chiaro, color crema |
| `github-light` | chiaro, fondo bianco |
| `solarized-light` | chiaro, avorio e a basso contrasto (anche i commenti) |

I colori di `nord`, `dracula`, `gruvbox-*`, `solarized-light` e `github-light` si rifanno a
[Nord](https://www.nordtheme.com) (Sven Greb), [Dracula](https://draculatheme.com) (Dracula
Theme), [Gruvbox](https://github.com/morhetz/gruvbox) (Pavel Pertsev),
[Solarized](https://github.com/altercation/solarized) (Ethan Schoonover) e al tema chiaro di
GitHub ([Primer](https://primer.style)), tutti con licenza MIT; qualche tono è ritoccato.

## Temi e linguaggi dell'utente

**Temi** (`themes/NOME`): righe `chiave valore` con i colori `#rrggbb`:
`name`, `foreground`, `background` (anche `none` per usare lo sfondo del terminale), una riga
per classe di sintassi, `match`, `popup`, `popup_sel`, `git_add`, `git_mod`, `git_del`. Ciò
che manca viene dal tema `dark` (in un tema con uno sfondo chiaro va quindi scritto anche
`popup`, il colore degli elenchi e del browser dei file). Un tema con il nome di uno
incorporato ne prende il posto. I colori si adattano al terminale: truecolor, 256 o 16
colori, rilevati da `$COLORTERM` e `$TERM`; con `NO_COLOR` si disattivano.

I temi con uno sfondo (come `light`) colorano anche barre, tab, riga di stato, elenchi e
cursore con i propri colori; senza sfondo (come `dark`) si usano i colori del terminale.

**Linguaggi** (`syntax/NOME`): file di testo con le stesse direttive dei linguaggi
incorporati (`name`, `ext`, `words`, `comment`, `region`, `decl`, `member`, …); il formato è
documentato all'inizio di `src/langs.c`, che contiene anche tutte le definizioni
incorporate come esempi. Aggiungere un linguaggio non richiede ricompilare.

## Snippet

Gli snippet tuoi stanno in `snippets/` della cartella di configurazione: `Linguaggio.snippets`
(`C.snippets`, `PHP.snippets`, `JavaScript.snippets`, …) e `all.snippets` per ogni linguaggio.
«Modifica gli snippet» (menu Modifica) apre il file, creandolo con un promemoria della sintassi e
l'elenco delle variabili; quando lo salvi viene controllato (l'errore si vede con la sua riga) e
gli snippet sono subito pronti. Mentre lo scrivi i suggerimenti propongono `snippet` (che scrive lo
schema da riempire), `disable` ed `endsnippet` a inizio riga, le variabili dopo `$` con il loro
significato, gli snippet incorporati dopo `disable` e, nel corpo, le parole chiave del linguaggio.

```
# Ciclo con indice                  ← la descrizione, mostrata negli elenchi
snippet fori
for (${1:i} = 0; $1 < ${2:n}; $1++) {
	$0
}
endsnippet

disable while                       ← nasconde uno snippet incorporato
```

- `$1`, `${2:predefinito}` sono i campi che Tab visita in ordine, `$0` è dove finisce (senza, alla
  fine); lo stesso numero scritto di nuovo ripete ciò che si scrive nel primo.
- `${1|uno,due|}` è una scelta: scritta la prima, quando si arriva al campo un elenco ne propone
  le voci (frecce, poi `Invio` o `Tab` mette quella scelta anche nelle ripetizioni; `Esc` chiude
  l'elenco, scrivendo si mette altro), `$$` un dollaro, un tab un livello di rientro del
  documento (anche gli spazi all'inizio delle righe vengono letti come livelli).
- Variabili: `$TM_FILENAME`, `$TM_FILENAME_BASE`, `$TM_DIRECTORY`, `$TM_FILEPATH`,
  `$TM_SELECTED_TEXT` (o `$SELECTION`), `$TM_LINE_NUMBER`, `$TM_LINE_INDEX`, `$CLIPBOARD`,
  `$CURRENT_YEAR`, `$CURRENT_YEAR_SHORT`, `$CURRENT_MONTH`, `$CURRENT_DATE`, `$CURRENT_HOUR`,
  `$CURRENT_MINUTE`, `$CURRENT_SECOND`, `$CURRENT_SECONDS_UNIX`, `$RANDOM`; anche
  `${NOME:predefinito}`. Una variabile sconosciuta (`$HOME`) resta com'è.
- Uno snippet con il nome di uno incorporato ne prende il posto.

Si leggono anche gli snippet di **VS Code**, copiati così come sono nella stessa cartella: i file
per linguaggio (`php.json`, `javascript.json`, `shellscript.json`, `c.json`, …) e i
`*.code-snippets` (con `scope` valgono per quei linguaggi, senza per tutti). Le trasformazioni con
espressioni regolari non sono applicate.

Gli snippet di un **progetto** stanno nella sua cartella (quella con `.xted`, `.git`,
`composer.json` o `package.json`): `.xted-snippets/` con gli stessi file, e i `*.code-snippets` di
`.vscode/`. Vincono su quelli dell'utente, che vincono su quelli incorporati.

## Macro

Una macro ripete una sequenza di tasti. `F9` comincia a registrare (la barra di stato mostra
`[REC]`), `F9` di nuovo smette; `Shift+F9` la riproduce dal punto in cui è il cursore. Si
registra tutto ciò che arriva come tasto, anche dentro le domande e i prompt (cerca, vai alla
riga, palette) e il testo incollato; il mouse no. Registrata su una riga e finita all'inizio
della seguente, si ripete riga dopo riga:

- **«Riproduci la macro più volte…»** chiede quante volte; `0` la ripete finché porta il cursore
  a una riga successiva (fino alla fine del file).
- **«Riproduci la macro su ogni riga selezionata»** la esegue dall'inizio di ciascuna riga della
  selezione, dall'alto, anche se la macro aggiunge o toglie righe.
- Un solo `Ctrl+Z` annulla tutto ciò che una riproduzione ha fatto, anche ripetuta.
- **«Salva la macro…»** la conserva con un nome in `macros/` della cartella di configurazione;
  **«Macro…»** le elenca: `Invio` ne esegue una (che diventa quella di `Shift+F9`), `Canc` la
  cancella.

Tutti i comandi sono nel menu **Macro** e nella palette. Il file `.macro` è testo, una riga per
azione, e si può scrivere a mano:

```
# xted macro
home
type - 
end
type ;
paste testo\nsu due righe
cmd save
down
```

`type` è il testo scritto, `paste` un incolla (`\n`, `\t`, `\\`), `cmd` un comando per id;
ogni altra riga è un tasto scritto come in `[keys]`.

## AI

xted non parla da solo con i servizi di AI: usa un programma che legge la richiesta su stdin e
scrive la risposta su stdout, indicato con `ai =` nel file `config` dell'utente (mai da un
`.xted` di progetto). Senza alcuna configurazione il primo comando dell'AI propone `claude -p`
(Claude Code) e, se si accetta, lo scrive nel `config` come modello `claude`; altrimenti dice come
impostarla e non manda nulla a nessuno. Chiavi, modello e connessione restano al programma:

```
ai = claude -p                      # Claude Code
ai = llm -m claude-sonnet-4.5       # llm (https://llm.datasette.io)
ai = ollama run qwen2.5-coder       # un modello locale con Ollama
ai = ~/bin/mia-ai                   # uno script tuo, per esempio con curl
```

Per usare più modelli si danno loro un nome nella sezione `[ai]`; `ai =` dice quale è in uso:

```
ai = sonnet

[ai]
sonnet = claude -p --model sonnet
opus   = claude -p --model opus
locale = ollama run qwen2.5-coder
```

**«Modello AI…»** (menu AI) ne mostra l'elenco, con il segno su quello in uso: `Invio` lo
sceglie, `Ins` ne aggiunge uno (nome e comando), `Ctrl+E` cambia il comando, `Canc` lo toglie.
Ogni cambiamento è scritto subito nel `config` dell'utente; un comando scritto direttamente in
`ai =` compare in cima all'elenco e, scegliendo un altro modello, diventa il modello `default`.
Una richiesta già in corso finisce con il modello con cui è partita, e la barra di stato ne mostra
il nome (`AI sonnet…`).

La richiesta contiene il nome e il linguaggio del file, il file stesso (al più `ai_context`
righe intorno alla parte, 2000 se manca la chiave) e la parte su cui si lavora: la selezione,
oppure la funzione o il metodo in cui è il cursore. Viene scritta in un file temporaneo nella
cartella di stato di xted e tolta alla fine. La risposta arriva mentre si continua a scrivere
(la barra di stato mostra `AI…`).

- **Messaggi e istruzioni** si scrivono in un pannello sotto il testo, un documento Markdown
  vero: più righe, selezione, copia e incolla, annulla. **`Alt+Invio`** invia (anche
  **`Ctrl+Invio`**, che serve su Windows Terminal, dove Alt+Invio mette a schermo intero);
  `Esc` chiude il pannello e tiene il testo per la volta dopo (anche dopo un riavvio, con la chat);
  `Alt+Su` e `Alt+Giù` richiamano i messaggi e le istruzioni già dati.
- **`F2` «Modifica con l'AI…»** apre il pannello per scrivere che cosa fare («aggiungi la
  gestione degli errori», «traduci i commenti in inglese»). La proposta
  compare in un pannello «[AI] proposta» come differenze (`-` le righe tolte, `+` quelle nuove):
  `Invio` la applica, con un solo `Ctrl+Z` per tornare indietro, `Esc` la scarta (e ferma l'AI se
  sta ancora rispondendo). Se nel frattempo il file è cambiato, la proposta non si applica.
- **`Shift+F2` «Chat con l'AI»** apre sotto un pannello «[AI]», con quello per il messaggio; la
  conversazione resta e accompagna i messaggi seguenti, insieme al file da cui la si è aperta.
  Nel pannello, `Invio` su un blocco di codice della risposta lo inserisce nel file al cursore;
  altrove apre un nuovo messaggio. `Shift+F2` dal pannello lo chiude. Se è aperta quando si
  esce, la sessione la conserva e la riapre al prossimo avvio. Con la chat aperta,
  **`F4`** la sposta di lato al testo o di nuovo sotto, con tutto ciò che contiene; la scelta
  si conserva con «Salva le impostazioni…» (`ai_chat = side`).
- **«Spiega con l'AI»** manda alla chat la selezione o la funzione al cursore; **«Documenta con
  l'AI»** propone i commenti di documentazione nello stile del linguaggio; **«Correggi l'errore con
  l'AI»** usa l'ultimo errore raggiunto con `F8` nel pannello dell'output e il codice intorno.
- **«Nuova chat con l'AI»** dimentica la conversazione, **«Ferma l'AI»** interrompe la risposta.

Tutti i comandi sono nel menu **AI** e nella palette.

## Sviluppo

Struttura dei sorgenti (`src/`):

| Modulo | Cosa fa |
|---|---|
| `term` | raw mode, schermo alternativo, segnali, `poll()`, tasti e mouse |
| `buffer`, `undo`, `utf8` | testo, modifiche, undo/redo, UTF-8; indipendenti dall'interfaccia |
| `render` | disegno differenziale, un solo `write()` per frame |
| `editor`, `edit`, `cursors`, `fold` | stato, ciclo degli eventi, comandi di modifica, multi-cursore |
| `syntax`, `langs`, `theme` | evidenziazione, definizioni dei linguaggi, temi |
| `macro`, `macrocmd` | macro da tastiera: dati e file `.macro`, registrazione e riproduzione |
| `ai`, `aicmd` | AI con un programma esterno: richiesta, codice della risposta, differenze, pannelli, modelli |
| `complete`, `symbols`, `stdsym`, `snippet`, `snipedit` | autosuggest, indice dei simboli, libreria standard compressa, snippet e i loro comandi |
| `search`, `find` | ricerca e sostituzione (regex POSIX) |
| `picker`, `fuzzy`, `files`, `commands`, `keymap` | liste filtrabili, ricerca fuzzy, comandi e scorciatoie |
| `config`, `cfgsave`, `editorconfig`, `indent` | configurazione, scrittura delle impostazioni, rilevamento dell'indentazione |
| `run`, `shell`, `errors`, `git`, `tags` | comandi esterni, errori del compilatore, Git, ctags |
| `session`, `mouse`, `util` | sessioni, mouse, utilità |

Le regole per chi modifica il codice (vincoli, stile, metodo di lavoro) sono in
[`CLAUDE.md`](CLAUDE.md) e le specifiche complete e la roadmap in [`SPEC.md`](SPEC.md).

La libreria standard usata dall'autosuggest sta in `tools/lib/*.txt` (alcuni file sono
generati da `tools/gen_py.py` e `tools/gen_c.py`) e viene compressa nel binario da
`tools/packlib.py`.

Le prove su terminale (`make smoke`, in `tests/smoke/`) lanciano l'editor su uno pseudo-terminale, gli mandano i tasti e leggono lo schermo con un piccolo emulatore (`vt.py`): palette, lingua, Ctrl+T, Ctrl+E, Ctrl+P, barra di ricerca, tema chiaro, salvataggio delle impostazioni, import automatici. Ogni scenario lavora in una cartella temporanea, con configurazione e stato propri.

I test (`make test`) provano buffer, undo/redo, ricerca, sintassi, configurazione,
salvataggio delle impostazioni, comandi e comportamento dell'editor senza terminale.

## Stato del progetto

Versione 0.22.0 (`src/version.h`).

Le fasi della roadmap di `SPEC.md` sono completate: nucleo, editing, sintassi, multifile,
ricerca, produttività, strumenti e, della fase avanzata, mouse e linguaggi aggiuntivi. Restano
il client LSP (opzionale) e le altre voci segnate *(da fare)* in `SPEC.md`. La guida è sempre a portata di `F1`.

## Licenza

xted è distribuito con licenza **MIT**: puoi usarlo, modificarlo e ridistribuirlo liberamente,
anche in programmi chiusi, mantenendo l'avviso di copyright. Il testo completo è nel file
[`LICENSE`](LICENSE).

Copyright (c) 2026 David Bigagli. La versione attuale è la **0.22.0** (`xted --version`, «Informazioni su
xted» nella palette, l'intestazione della guida `F1`).
