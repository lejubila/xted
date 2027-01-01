# Specifiche di xted

Iniziate il 7 novembre 2026, riordinate il 28 novembre 2026 · David

Questo documento dice **cosa fa** l'editor ed è la fonte di verità sulle funzionalità. Come è
fatto il codice (moduli, funzioni, strutture dati) è in `CLAUDE.md`; l'uso è descritto nel
`README` e nelle pagine del manuale. Le voci segnate *(da fare)* non sono ancora realizzate.

## Obiettivi e vincoli

Un editor di testo da terminale, per Linux e per Windows 10/11.

- **Linguaggio**: C99 con la sola libc POSIX.
- **Zero dipendenze**: niente ncurses né librerie esterne; il terminale si controlla con termios
  e sequenze ANSI/VT100 scritte a mano.
- **Un unico binario** sotto **1 MB** (statico con musl su Linux; `xted.exe` su Windows, con
  le API Win32 al posto di quelle POSIX e senza espressioni regolari). `tools/release.sh`
  controlla il limite di tutti. Fino alla 0.14 il limite era 640 KB, fino alla 0.16 704 KB, poi 768 KB fino alle macro.
- **Architetture** delle release: Linux x86_64, aarch64, armv7 e armv6 (i Raspberry Pi; gli ARM
  compilati con `zig cc`), Windows x86_64 e ARM64.
- **Avvio** sotto 50 ms.
- **Build**: un solo `Makefile`, con `gcc` o `clang`; di predefinito statico con `musl-gcc`,
  `make DYNAMIC=1` per il dinamico, `make WIN=1` per Windows (MinGW-w64), `make ARCH=…` per ARM.
- **Nome**: `xted` (X = Unix/Linux, T = text/terminal, ED = editor), con `xt` come comando breve.
- **Licenza**: MIT (file `LICENSE`).
- **Scorciatoie** in stile moderno (Ctrl+S, Ctrl+C, Ctrl+V, Ctrl+Z), rimappabili.
- **Ispirazione**: kilo di antirez per la base, nano per la semplicità, micro per i comandi
  familiari.

## Terminale

- **Raw mode**, con il terminale ripristinato all'uscita, su crash (SIGSEGV, SIGABRT) e su
  SIGTERM; **alternate screen** (all'uscita il terminale torna com'era).
- **Ridimensionamento** della finestra (SIGWINCH).
- **Rendering differenziale**: si ridisegnano solo le righe cambiate, con un solo `write()` per
  fotogramma.
- **UTF-8 completo**: cursore per carattere, caratteri larghi (CJK, emoji) con una tabella
  `wcwidth` interna.
- **Colori**: 16, 256 e truecolor, rilevati da `$COLORTERM` e `$TERM` (sceglibili anche a mano);
  `NO_COLOR` li toglie.
- **Input**: tasti speciali e combinazioni (Ctrl, Alt, Shift), bracketed paste, eventi di focus,
  mouse SGR.
- **Fine riga**: LF o CRLF rilevati e conservati, come l'assenza del newline finale.
- **Nessun lavoro in background inutile**: il ciclo principale attende l'input con `poll()`.

## File e buffer

- **Riga di comando**: `xted file1 file2 …`, `xted file.c:120` (alla riga 120, anche
  `file:riga:colonna`), `xted -` legge da stdin.
- **Buffer multipli** con tab in alto (indicatore di modifica, la cifra di Alt+1…Alt+8 e
  Alt+9 sull'ultimo), elenco dei buffer, successivo e precedente, Alt+1…Alt+8 il buffer in quella
  posizione nel pannello corrente, Alt+9 l'ultimo.
- **Split** orizzontale e verticale, con bordi ridimensionabili da tastiera e con il mouse: il
  pannello nuovo ha un buffer vuoto suo; chiudere un buffer (Ctrl+W) lascia nel suo pannello un
  buffer vuoto, e un buffer vuoto si chiude col suo pannello.
- **File browser** nel pannello laterale: apri, crea file e cartelle, rinomina, elimina.
- **Salva con nome**: nel prompt Tab apre l'elenco della cartella del percorso scritto
  (sottocartelle, poi i file in grigio, i nascosti in fondo): Invio entra in una cartella o
  sceglie un file, Backspace sale, Ins crea una cartella, scrivendo si filtra o si dà un nome
  nuovo; il percorso scelto torna nel prompt.
- **Apertura rapida** (Ctrl+P) con ricerca fuzzy dei file del progetto: l'elenco si apre subito e
  si riempie mentre la cartella viene letta, anche su dischi lenti.
- **Salvataggio**: salva, salva con nome, salva tutti; scrittura atomica (file temporaneo e
  `rename`) che conserva i permessi.
- **Protezione**: conferma prima di chiudere file non salvati; avviso se il file cambia su disco.
- **Codifiche**: UTF-8, UTF-8 con BOM, UTF-16 LE e BE (dal BOM), Windows-1252 (un file che non è
  UTF-8 valido) e ISO-8859-1 (da `charset`); il file si salva nella sua codifica. «Riapri con la
  codifica…» e «Salva con la codifica…» (anche con un clic sulla codifica nella barra di stato);
  se la codifica non può scrivere un carattere, il salvataggio propone UTF-8.
- **Buffer senza nome conservati** tra le sessioni (come Notepad++), scritti pochi secondi dopo
  ogni modifica.
- **Recupero dopo un crash** dei file con nome: una copia delle modifiche non salvate in
  `$XDG_STATE_HOME/xted/recover/`, scritta al più ogni 2 s (meno spesso per i file grandi: almeno
  20 volte il tempo dell'ultima scrittura) e tolta al salvataggio o all'uscita; riaprendo il file
  dopo un crash xted propone di recuperarla (Ctrl+Z torna al file), «Recupera file…» elenca le
  copie rimaste; un file già aperto in un altro xted viene segnalato; `recover = off` le spegne.
- **Nuova versione**: all'avvio, al più una volta al giorno, xted scarica in background con
  `curl` (o `wget`) il `SHA256SUMS` dell'ultima release di GitHub e ne legge la versione (in
  `$XDG_STATE_HOME/xted/update` l'ora e l'esito); una più nuova è segnalata da un messaggio e da un
  segno `↑ 0.22.0` nella barra di stato, che apre la pagina «[Aggiornamento]» (versione, note,
  comandi di `install.sh` e `install.ps1`, o quello del pacchetto da cui viene xted). Senza rete non dice nulla. `update_check = off` (o
  «Controllo aggiornamenti all'avvio» nelle Opzioni e nella palette) lo spegne; «Controlla
  aggiornamenti» nella Guida chiede subito.
- **Sessione** per cartella: file aperti e posizione del cursore, pannelli, e la chat dell'AI
  se è aperta all'uscita (testo, conversazione, file di riferimento; la proposta di F2 no).
- **File recenti** (Alt+Shift+P): gli ultimi 100 file aperti in qualsiasi cartella, dal più
  recente, riaperti dove era il cursore; condivisi tra gli xted aperti; `recent_files = off` non
  li tiene.
- **File speciali**: sola lettura, avviso sui file binari, file grandi (100 MB e oltre) senza
  bloccare l'editor.
- **Istanza unica**: un `xted` aperto riceve i file aperti dagli altri e dal desktop.
- **Editor esadecimale** (Alt+Shift+H, nel menu Visualizza): il file come byte (offset, cifre
  esadecimali, gli stessi come testo, 16 per riga o meno se il pannello è stretto), al posto del
  testo nella stessa tab e di nuovo testo con lo stesso tasto, chiedendo prima di salvare le
  modifiche. Sovrascrittura o inserimento (Ins), Canc e Backspace tolgono byte, Tab passa tra le
  due colonne, Shift seleziona; undo e redo, Ctrl+G va a un offset (`0x1A0`, `416`, `+16`),
  Ctrl+F cerca byte (`de ad be ef`) o un testo, Ctrl+C copia come cifre o come testo, Ctrl+V
  incolla; i byte cambiati e non salvati sono evidenziati; la barra di stato dà l'offset e i
  valori sotto il cursore (u8, u16, u32, little e big endian). Il salvataggio scrive i byte
  esatti, in modo atomico; oltre 64 MB il file si legge a finestre ed è in sola lettura. Un file
  con byte NUL lo propone nel messaggio. La sessione ricorda la vista esadecimale (una riga
  `hex` dopo quella del file) e il recupero dopo un crash conserva i byte (`hex` nella riga
  del cursore della copia). `--hex` apre i file in esadecimale, `--cat --hex` li stampa come
  `hexdump -C` (colori su un terminale), `--view --hex` li mostra da leggere. Confronto di due
  file («Confronta con…», `xted --hex --diff a b`): affiancati, i byte diversi evidenziati, lo
  scorrimento insieme, il numero delle differenze nella barra di stato, F8/Shift+F8 alla
  successiva/precedente; «Elenco delle differenze» in un pannello sotto, Invio su una riga ci
  va.

## Editing

- **Immagini**: i file PNG (tutti i tipi, interlacciati), JPEG (baseline e progressivo,
  orientamento EXIF), GIF (il primo fotogramma), BMP, ICO e PNM si aprono come immagini, con
  decodificatori scritti a mano (`image.c`, `png.c`, `jpeg.c`), disegnate con mezzi blocchi
  `▀` a colori (due pixel per cella; senza colori, caratteri secondo la luminosità). Una tab in
  sola lettura: adattata al pannello, `+`/`-` zoom, `0` adatta, `1` un pixel per mezza cella,
  frecce, rotella e trascinamento scorrono, PgSu/PgGiù le altre immagini della cartella (per
  nome), Tab la scacchiera sotto i pixel trasparenti (accesa di base); la barra di stato dà
  formato, dimensioni, peso e zoom; Alt+Shift+H i byte e ritorno. Il browser dei file mostra
  l'immagine su cui si trova nel pannello attivo, Invio la apre in una tab. `xted foto.png`,
  `xted --view foto.png` (a tutto schermo), `xted --cat foto.png` (mezzi blocchi larghi quanto
  il terminale; in una pipe i byte del file). File oltre 64 MB e immagini oltre 50 megapixel
  non si mostrano (si aprono i byte), come un'immagine che xted non sa leggere. Con un terminale
  che ha un protocollo grafico (kitty, Sixel, iTerm2) l'immagine è disegnata con i pixel veri
  (`gfx.c`): la prima volta che se ne mostra una xted chiede al terminale (la domanda di kitty,
  la dimensione della cella, poi gli attributi DA1: `4` è Sixel; iTerm2 e WezTerm dalle
  variabili d'ambiente), mezzi blocchi finché non risponde e sempre in tmux e screen; mezzi
  blocchi anche mentre un menu o una lista coprono il pannello. Chiave `images = auto | kitty |
  sixel | iterm | blocks` (comando «Immagini» nella palette e nel menu Impostazioni, salvabile).
  `--cat` usa lo stesso protocollo sul terminale.
- **Movimento**: frecce, Home/End («smart home»), PgUp/PgDn, inizio e fine file, parola per
  parola.
- **Selezione**: Shift+movimento, tutto, parola, riga; selezione a blocco (colonne) *(da fare)*.
  Modalità selezione (Ctrl+Spazio o F7, per i terminali che non mandano Shift con le frecce): i
  tasti di movimento estendono la selezione senza Shift, e come nel Visual mode di Vim valgono
  `h j k l`, `w b e`, `0 ^ $`, `gg G`, `o` (scambia i capi), `V` (righe intere), `y` copia, `d`/`x`
  tagliano, `p` incolla, Canc cancella; queste azioni chiudono la modalità, Esc la chiude
  togliendo la selezione, le altre lettere non scrivono e gli altri comandi la chiudono e agiscono
  sulla selezione.
- **Appunti**: interni con storico (kill ring), di sistema (wl-copy, xclip, xsel; API di Windows)
  o via OSC 52; copia e taglia la riga intera senza selezione. Lo storico si vede e si sceglie
  in una lista (`Alt+Shift+V`): la voce scelta torna in cima, `Canc` la toglie; solo in memoria.
- **Undo/redo** illimitato, con le modifiche consecutive raggruppate.
- **Righe**: duplica, cancella, sposta su e giù, unisci.
- **Indentazione** di blocchi con Tab e Shift+Tab.
- **Commento** di riga o selezione secondo il linguaggio.
- **Multi-cursore**: alla prossima occorrenza (Ctrl+D), a tutte, sopra e sotto, con Alt+clic.
- **Sovrascrittura** (Ins).
- **Filtro** (Alt+K): la selezione passa a un comando esterno e viene sostituita dal suo output;
  il comando si scrive o si sceglie da una lista (quelli salvati in `[filters]` del config o del
  `.xted`, gli ultimi 10 usati).
- **Formattazione al salvataggio** (`format` per linguaggio: `off`, `auto` o un comando con `%f`
  e `%t`): `auto` sceglie il formattatore dai file di configurazione del progetto; se manca o
  fallisce il file si salva com'è; «Formatta il documento» (Alt+Shift+F; senza formattatore apre
  la scelta), «Formattatore…» (auto, off, quelli noti per il linguaggio, un comando), «Salva
  senza formattare».
- **Parole e maiuscole**: cancellazione della parola precedente e successiva (Ctrl+Backspace,
  Ctrl+Canc); maiuscole, minuscole (Alt+Shift+U, Alt+Shift+L) e iniziali maiuscole della
  selezione o della parola sotto il cursore.
- **Da fare**: inserimento di un carattere per codice Unicode.

## Programmazione

Evidenziazione, indentazione e suggerimenti sono interni: nessun language server obbligatorio.

### Evidenziazione della sintassi

- **Motore a regole** con le definizioni dei linguaggi come dati testuali, anche dell'utente
  (`~/.config/xted/syntax/`, senza ricompilare); stato per riga per i costrutti su più righe
  (commenti, stringhe, heredoc) e per i linguaggi incorporati (JS e CSS in HTML, HTML in PHP).
- **Rilevamento** del linguaggio da estensione, nome del file, shebang e modeline.
- **Linguaggi**: C/C++, Python, JavaScript, TypeScript, Shell, Markdown, PHP, HTML, PHP/HTML, XML,
  CSS, JSON, YAML, TOML, SQL, Go, Rust, Java, C#, Ruby, Makefile, Dockerfile, Diff, Dotenv, Lua,
  Kotlin, Swift, Perl, INI, Batch, PowerShell.
- **Variabili nelle stringhe** dei linguaggi che le espandono (Shell, PowerShell, PHP, Perl,
  Kotlin, Swift, Makefile, Dockerfile, Dotenv, template di JS/TS, f-string di Python, `$"…"` di
  C#, Ruby, Batch) nel colore delle variabili; il codice dentro un'interpolazione (`${…}`, `{…}`,
  `#{…}`, `\(…)`, `$(…)`) è colorato come il linguaggio e le sue virgolette non chiudono la
  stringa (sulla stessa riga).
- **Casi particolari**:
  - Markdown: anteprima resa in un pannello accanto (Alt+U), aggiornata mentre si scrive e
    sincronizzata col cursore; scorciatoie di formattazione (titoli con Alt+Shift+cifra); suggerimenti a inizio riga, nei
    blocchi di codice e nei link; gli elenchi continuano con Invio. Da riga di comando:
    `xted --cat file…` stampa l'anteprima ed esce (colori solo su un terminale; larga quanto
    il terminale, o `$COLUMNS`), `xted --view file` la mostra a tutto schermo da leggere
    (`Editor.viewer`: scorrere, cercare, copiare, `q` esce; nessuno stato salvato). Gli altri
    file sono sorgenti: `--cat` li colora sul terminale (tab come spazi) e li copia byte per
    byte in una pipe, `--view` li mostra in sola lettura con l'evidenziazione dell'editor;
    `--lang nome` impone il linguaggio (`text` nessuno, `Markdown` il sorgente non reso).
  - JSON: chiavi colorate; comandi «Controlla JSON», «Formatta JSON», «Compatta JSON» e
    controllo al salvataggio.
  - YAML: chiavi, ancore, tag e blocchi `|`/`>`.
  - Dotenv (`.env`, `.env.*`, `*.env`): nomi delle variabili e valori.
  - Batch: commenti `rem` e `::`, variabili `%x%`, `%1`, `%~dp0`, `%%i`, `!x!`, etichette.
  - PowerShell: cmdlet, operatori `-eq`, parametri, `$env:x`, commenti `<# #>`, here-string.
  - Lua: commenti e stringhe lunghe (fino a `[==[`), etichette, `<const>`/`<close>`.
- **Temi**: `dark` (predefinito, sullo sfondo del terminale), `light`, `nord`, `dracula`,
  `gruvbox-dark`, `contrast`, `dos-blue`, `gruvbox-light`, `github-light`, `solarized-light`
  (`scuro` e `chiaro` si accettano ancora). Alt+T apre l'elenco con l'anteprima di quello
  evidenziato. Altri temi in `~/.config/xted/themes/`; uno con il nome di un incorporato ne prende
  il posto. In ogni tema gli operatori hanno un colore diverso dal testo, e un tema con uno
  sfondo colora tutto lo schermo (barre, elenchi, browser), senza lasciare i colori del terminale.
- **Editor dei temi** («Modifica tema…»): un pannello a destra con i colori del tema in uso;
  frecce su e giù scelgono la voce, Invio apre la tavolozza sotto l'elenco (colori del tema, grigi,
  12 tinte × 6 luminosità; le frecce mostrano subito il colore, Invio sceglie, Esc torna indietro;
  clic su un colore), sinistra e destra regolano tonalità, saturazione o luminosità
  (Tab sceglie quale, Shift fa passi più grandi), `#` scrive `#rrggbb`, Canc riporta la voce
  com'era, Ctrl+Z annulla, Spazio sullo sfondo usa quello del terminale. Il resto dello schermo
  mostra subito il tema cambiato, il pannello resta col tema di partenza; due pagine di esempio
  (codice PHP e, in un pannello sotto, Markdown) mostrano le classi di sintassi. Ctrl+S lo salva con un nome
  in `~/.config/xted/themes/` e lo mette in uso; barre, tab e selezione restano calcolate da testo
  e sfondo.

### Indentazione

- **Autoindent** e **smart indent** (un livello in più dopo `{`, `:` in Python, `(`; uno in meno
  alla `}`).
- **Coppie automatiche** (`autopair`, per linguaggio): `(` `[` `{` `"` `'` (e il backtick in
  JS/TS/Markdown/Shell) inseriscono la chiusura; la chiusura presente si scavalca, Backspace in
  una coppia vuota le toglie entrambe, una selezione viene racchiusa, Invio tra `{}` mette la
  graffa su una riga propria. Non in stringhe e commenti, davanti a una parola, con più cursori;
  le virgolette no nel testo semplice, in Markdown e in Diff, l'apostrofo no in Rust.
- **Tab o spazi** per linguaggio (`expand_tab`, `tab_width` per disegnare un tabulatore,
  `indent_width` per un livello); stile rilevato dal file aperto; comandi per scegliere,
  convertire e rilevare l'indentazione; la barra di stato mostra `Spazi N` o `Tab N`.
- **Precedenza**: comando dell'utente, `.xted` del progetto, configurazione dell'utente,
  `.editorconfig`, stile del file, predefiniti.
- **`.editorconfig`**: `indent_style`, `indent_size`, `tab_width`, `trim_trailing_whitespace`,
  `insert_final_newline`, `charset`; `end_of_line` *(da fare)*.

### Aiuti alla scrittura

- **Parentesi**: la coppia corrispondente evidenziata e il salto ad essa.
- **Vai al simbolo** (Ctrl+T): elenco filtrabile di classi, funzioni, metodi, proprietà e costanti
  del file, nell'ordine in cui compaiono, con i membri qualificati dalla classe e i parametri; parte
  dalla definizione sopra il cursore. Non elenca i membri dichiarati solo in un commento
  (`@method`), gli attributi creati da assegnazioni né le variabili.
- **Autosuggest**: popup con i membri dopo `->`, `::` e `.`, i simboli del file, dei file inclusi
  e della libreria standard, le parole dei buffer aperti, le parole chiave e gli snippet; filtro
  fuzzy; Tab e Invio scelgono (Invio la voce evidenziata, la prima se non ci si è mossi).
  - Le variabili locali e i parametri della funzione hanno la precedenza (PHP, Python, JS/TS, C);
    dove va il tipo di un parametro si propongono solo tipi e classi.
  - Per una chiamata nota la barra di stato mostra la firma con il parametro corrente.
- **Funzione corrente** nella barra di stato: «dentro Classe::metodo», dall'indice di Ctrl+T (la
  funzione o il metodo che contiene il cursore, altrimenti la classe); `current_function = off`
  o un comando della palette la nascondono.
  - Accettando un simbolo si aggiunge ciò che serve per usarlo, nello stile del linguaggio e nel
    gruppo giusto: `#include` (C/C++, anche per gli header del progetto), `import`/`from … import`
    (Python), `import` o `require` (JS/TS), `use`, `use function`, `use const` o `require_once`
    (PHP), `import` (Go, secondo goimports; Java), `use` (Rust, secondo rustfmt), `using` (C#).
  - Si propongono anche i simboli del progetto non ancora importati: header C, moduli JS/TS e
    Python, pacchetti del modulo Go, item `pub` del crate Rust, classi PHP (mappa PSR-4 di
    Composer, alias di Laravel, facade), tipi C# dei progetti raggiunti, classi Java dei moduli
    Maven/Gradle da cui dipende il file.
  - Dove un programma legge una variabile d'ambiente (`env('`, `process.env.`, `os.getenv('`,
    `$` in Shell, …) si propongono le variabili dei file `.env*` dalla cartella del file alla
    radice, col nome del file e senza il valore.
  - Le scansioni del progetto hanno un limite di tempo e proseguono mentre l'utente non scrive.
- **Macro da tastiera**: F9 registra e ferma (`[REC]` nella barra di stato), Shift+F9 riproduce;
  i tasti dei prompt e delle domande sono registrati e riprodotti, il mouse no. «Riproduci la
  macro più volte…» (N, o 0 finché il cursore va a una riga successiva), «Riproduci la macro su
  ogni riga selezionata»; una riproduzione si annulla con un solo Ctrl+Z. Macro con nome in
  `<config>/macros/<nome>.macro` (testo: `type`, `paste`, `cmd`, tasti come in `[keys]`),
  «Salva la macro…» e «Macro…» (Invio esegue, Canc cancella). Menu Macro.
- **AI** con un programma esterno (`ai =` del file dell'utente, es. `claude -p`, `llm`,
  `ollama run …`: legge la richiesta su stdin e risponde su stdout; senza la chiave il primo
  comando propone `claude -p` e lo scrive solo se accettato, altrimenti non si invia nulla). La richiesta ha la selezione, o la definizione al cursore, e il file (al più
  `ai_context` righe intorno, 2000); la risposta arriva senza bloccare l'editor.
  - Messaggi e istruzioni si scrivono in un pannello «[AI] messaggio» sotto il testo
    (documento Markdown: più righe, copia e incolla, senza suggerimenti automatici): Alt+Invio
    o Ctrl+Invio (Windows Terminal tiene Alt+Invio per lo schermo intero) invia, Esc chiude e
    tiene il testo come bozza (anche nella sessione), Alt+Su e Alt+Giù
    richiamano quelli dati.
  - F2 «Modifica con l'AI…»: un'istruzione, e la proposta in un pannello di differenze
    («[AI] proposta»: Invio applica in un solo annullamento, Esc scarta).
  - Shift+F2 «Chat con l'AI»: un pannello «[AI]» con la conversazione; Invio su un blocco di
    codice lo mette nel file, altrove scrive un nuovo messaggio. F4 (solo con la chat aperta)
    la sposta di lato al testo o sotto, senza perderne il contenuto; `ai_chat = below|side`.
  - «Spiega con l'AI», «Documenta con l'AI», «Correggi l'errore con l'AI» (l'errore di F8),
    «Nuova chat con l'AI», «Ferma l'AI». Menu AI.
  - Più modelli nella sezione `[ai]` (`nome = comando`), `ai =` sceglie quale; «Modello AI…»
    li elenca (Invio sceglie, Ins aggiunge, Ctrl+E cambia il comando, Canc toglie) e scrive
    subito il file dell'utente.
  - Completamento inline (testo in grigio accettato con Tab) *(da fare)*.
- **Snippet** con segnaposti navigabili; lo stesso segnaposto ripetuto (mirror) segue ciò che si
  scrive nel primo.
  - Snippet dell'utente in `<config>/snippets/` (`Linguaggio.snippets`, `all.snippets`, formato
    `snippet nome … endsnippet` con `# descrizione` e `disable nome`) e del progetto
    (`.xted-snippets/` e `.vscode/*.code-snippets` nella cartella del progetto); precedenza:
    progetto, utente, incorporati. Letti anche i file di VS Code (`<id>.json`, `*.code-snippets`
    con `scope`): scelte (quando il campo è raggiunto un elenco ne propone le voci; Invio o Tab
    mette quella scelta nel campo e nelle sue ripetizioni), variabili (`$TM_FILENAME`, `$TM_SELECTED_TEXT`, `$CLIPBOARD`,
    `$CURRENT_YEAR`, …), segnaposti annidati come testo; le trasformazioni no.
  - Comandi nel menu Modifica, senza tasto: «Inserisci snippet», «Snippet dalla selezione»,
    «Modifica gli snippet» (linguaggio, poi utente o progetto; il file nuovo ha un promemoria della
    sintassi e l'elenco delle variabili), «Copia uno snippet incorporato». Un file `.snippets` ha
    la sua evidenziazione ed è controllato al salvataggio; i suggerimenti propongono `snippet` (che
    scrive lo schema), `disable` e `endsnippet` a inizio riga, le variabili dopo `$`/`${`, gli
    snippet incorporati dopo `disable` e nel corpo le parole chiave del linguaggio del file.
- **Folding** per indentazione o parentesi.
- **Al salvataggio**, a scelta: spazi finali tolti, newline finale aggiunto.
- **Caratteri invisibili** (tab e spazi) mostrabili; guide di indentazione *(da fare)*.

### Strumenti

- **Esecuzione di comandi** (Alt+R/F5) con l'output in un pannello; il comando si scrive o si
  sceglie da una lista (quelli salvati in `[run]` del config o del `.xted` di progetto, gli
  ultimi 10 usati, ricordati in `$XDG_STATE_HOME/xted/commands`).
- **Errori del compilatore**: `file:riga:colonna` nell'output, con il salto all'errore (F8).
- **Git**: indicatori nel margine delle righe aggiunte, modificate e cancellate, con il comando
  `git` (senza librerie). Chi ha cambiato la riga corrente (Alt+Shift+B, `git blame`: commit,
  autore, data, oggetto nella riga dei messaggi) e il confronto del buffer con l'ultimo commit
  (Alt+Shift+D: diff unificato in un pannello, Invio va alla riga del file).
- **Vai alla definizione** (F12, Ctrl+clic): dall'indice dei simboli, anche in un altro file; un
  metodo nella classe dell'oggetto e nelle sue basi, una variabile porta alla classe dell'istanza,
  in C il corpo vince sul prototipo; più definizioni in un elenco. Senza risultati, il file `ctags`.
- **Client LSP** su stdin/stdout per completamento e diagnostica, solo se un server è installato
  *(da fare, opzionale)*.

## Ricerca e navigazione

- **Ricerca incrementale** (Ctrl+F) con tutte le occorrenze evidenziate; maiuscole/minuscole,
  parola intera, espressioni regolari (POSIX ERE della libc; non su Windows).
- **Sostituzione**: singola, tutte, con conferma, nella selezione; gruppi di cattura.
- **Cerca nei file** del progetto, con l'elenco dei risultati.
- **Vai alla riga** (Ctrl+G), anche alla colonna.
- **Cronologia dei salti** (Alt+Shift+Sinistra e Alt+Shift+Destra): indietro e avanti tra i punti
  da cui si è saltato (simbolo, definizione, riga, ricerca, risultato, errore, parentesi, altro
  file), come in un browser; al più 100, per la sessione.
- **Segnalibri** su righe *(da fare)*.
- **Command palette** (Alt+X): tutti i comandi cercabili per nome. Con la ricerca vuota sono
  divisi in sezioni: prima le azioni per gruppo, poi le impostazioni. Ogni riga ha il nome, il
  valore di un'impostazione (●/○, in evidenza se attiva) e le scorciatoie, in colonne. Invio su
  un'impostazione la cambia e lascia la palette aperta; riaprendola si torna sull'ultimo comando.
  Digitando, le intestazioni spariscono e resta l'ordine per punteggio. Anche gli elenchi di
  Ctrl+T e di «Salva le impostazioni…» hanno colonne e colori distinti.

## Interfaccia

- **Numeri di riga** ed evidenziazione della riga corrente; numeri relativi *(da fare)*.
- **Barra di stato**: nome del file, modifica, linguaggio, riga e colonna, codifica, fine riga,
  indentazione, firma della chiamata.
- **Barra dei tasti** con i pulsanti del contesto (cliccabili), nella riga dei messaggi, in una
  riga propria o nascosta.
- **Barra dei menu** in alto (F10, `menubar`): File, Modifica, Selezione, Cerca, Vista,
  Strumenti, Markdown, Opzioni, Guida con tutti i comandi e le loro scorciatoie, voci in grigio
  quando non servono, ✓ sulle impostazioni attive; a destra i pulsanti indietro/avanti nei salti,
  Salva, Annulla, Ripeti, Cerca. Col mouse e da tastiera.
- **Riga dei messaggi** per prompt, conferme ed errori: un messaggio è un blocco in grassetto nel
  colore delle parole chiave del tema, un errore nel colore delle righe tolte (video inverso senza
  colori), così si stacca dai tasti accanto. Il testo di prompt, barra di ricerca e ricerca delle
  liste ha un cursore (`lineedit.c`): frecce e Ctrl+frecce, Home, Fine, Backspace e Canc (Ctrl:
  una parola), incolla della prima riga.
- **Scorrimento** con margine e orizzontale per le righe lunghe; righello a una colonna *(da fare)*.
- **A capo visivo** (Alt+Shift+Z, `wrap` per linguaggio, attivo per Markdown e testo): le righe
  lunghe continuano sotto, a capo dopo uno spazio, rientrate come la riga o la voce di elenco;
  Su/Giù per righe dello schermo.
- **Mouse**: clic, doppio e triplo clic, trascinamento, rotella, Alt+clic, tab, browser, bordi.
- **Guida** (F1): documento in sola lettura generato dai comandi e dalle scorciatoie in uso,
  tradotto come il resto dell'interfaccia; «Informazioni su xted» e una schermata iniziale.
- **Caratteri grafici** unicode, windows o ascii, per i font che non li hanno tutti.
- **Desktop**: voce nel menu delle applicazioni e «Apri con» su Linux (con l'icona di xted nella
  dock per i terminali che lo permettono) e su Windows (con la console classica, a scelta,
  l'icona di xted sulla barra delle applicazioni).

## Configurazione

- **`~/.config/xted/config`** (su Windows `%APPDATA%\xted\config`): righe `chiave = valore`, con
  sezioni per linguaggio e `[keys]` per le scorciatoie. L'editor funziona senza alcun file.
- **Scorciatoie da tastiera…** (menu Opzioni, palette): elenco dei comandi con i tasti in uso,
  ricerca per nome o per tasto; Invio cattura il tasto nuovo (al posto dei vecchi), Ins ne aggiunge
  uno, Canc ne toglie uno, Ctrl+R rimette i predefiniti; domanda prima di prendere il tasto di un
  altro comando o uno che sposta e modifica nel testo; «Prova un tasto» dice come arriva un tasto e
  cosa fa. Scritto subito in `[keys]` del file utente, solo le differenze dai predefiniti.
- **`.xted` di progetto** (il più vicino al file), stesso formato: le chiavi per linguaggio battono
  il file utente; le chiavi globali (`theme`, `mouse`, `git`, `clipboard`) si leggono all'avvio
  dal `.xted` più vicino al primo file aperto.
- **Salva le impostazioni…**: scrive ciò che è stato cambiato con i comandi (indentazione, tema,
  autosuggest, coppie automatiche, mouse, Git, appunti) nel file scelto: utente (globale o del
  linguaggio), `.xted` del progetto o `.editorconfig` (solo indentazione), anche per gli altri
  documenti aperti; dice se la destinazione verrebbe ignorata da un file più forte; conserva
  commenti e ordine.
- **Lingua dell'interfaccia**: i testi del codice sono in inglese e si traducono da cataloghi
  esterni (`lang/<codice>`), non incorporati nel binario. Chiave `language = auto|en|it` (`auto`
  da `LC_ALL`, `LC_MESSAGES`, `LANG`) e comando «Language». Una traduzione con conversioni
  `printf` diverse viene scartata.

## Prestazioni e qualità

- Memoria a riposo sotto 5 MB con un file piccolo aperto.
- Apertura di un file da 10 MB in meno di un secondo; evidenziazione calcolata solo sulle righe
  visibili più lo stato necessario.
- Compilazione senza warning con `-Wall -Wextra -pedantic`.
- Test automatici (`make test`, anche con AddressSanitizer e UBSan: `make SAN=1`) e prove sul
  terminale (`make smoke`); verifica con Valgrind *(da fare)*.
- Pagine del manuale (`man/xted.1`, `man/it/xted.1`) e `README` con l'elenco dei comandi.
- Release con `tools/release.sh`: binari, archivi, script di installazione per Linux e Windows,
  pacchetti `.deb`, `.rpm`, `.apk` e Arch (`packaging/nfpm.yaml`, non firmati), `SHA256SUMS`.

## Roadmap

Le fasi si affrontano una alla volta, ciascuna compilata, provata e con i suoi test prima della
successiva.

1. **Nucleo**: raw mode, rendering, apertura e salvataggio, movimento, modifica, UTF-8, barra di
   stato. *Fatta.*
2. **Editing**: selezione, appunti, undo/redo, operazioni sulle righe, autoindent. *Fatta.*
3. **Sintassi**: motore di evidenziazione, linguaggi, temi, parentesi corrispondenti. *Fatta.*
4. **Multifile**: buffer, tab, split, apertura fuzzy, file browser, sessioni. *Fatta.*
5. **Ricerca**: ricerca incrementale, regex, sostituzione, cerca nei file, vai alla riga.
   *Fatta.*
6. **Produttività**: autosuggest, snippet, multi-cursore, commenti, folding, command palette.
   *Fatta.*
7. **Strumenti**: esecuzione di comandi, errori, Git, configurazione e scorciatoie. *Fatta.*
8. **Avanzato**: mouse e linguaggi aggiuntivi *fatti*; client LSP *(da fare, opzionale)*.

Oltre alla roadmap sono venuti: il port per Windows, l'anteprima Markdown, l'istanza unica e
l'integrazione col desktop, la lingua dell'interfaccia, i buffer senza nome conservati, le
release. Restano le voci *(da fare)* sopra.
