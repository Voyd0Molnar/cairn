# CAIRN — specyfikacja

Wersja dokumentu: 2026-12-02 (po pierwszym przeglądzie).

## Jednym zdaniem

Natywna aplikacja Qt dla Linuksa, która mapuje biblioteki Steama, pliki gier,
prefixy Protona i shader cache na dyskach i filesystemach, a potem — na wyraźne
polecenie — robi punkty przywracania prefixów i katalogów gier.

## Problem

Steam rozrzuca dane jednej gry po kilku katalogach i dyskach. Lista gier nie mówi,
ile zajmuje instalacja, prefix i shader cache, na jakim filesystemie leży każdy
z tych elementów ani co zostało po grze przeniesionej lub odinstalowanej.

## Zasady

- **Najpierw obserwacja, potem akcja.** Skan niczego nie zmienia.
- **Bez cichego sprzątania.** Usuwanie nigdy nie jest automatyczne.
- **Lokalność.** Inwentaryzacja i historia operacji zostają na dysku użytkownika.
  Sieć tylko dla danych ProtonDB, jeśli użytkownik to włączy.
- **Jawne ograniczenia.** Aplikacja mówi, czego nie może zrobić i dlaczego.
- **Wiele dysków.** Każda ścieżka jest rozpatrywana względem swojego mountu.
- **Użytkownik sam jest swoim supportem.** Czytelne logi, raport tekstowy/JSON z CLI.

## Zakres wersji

### 0.1 — mapa (tylko odczyt)

- Wykrycie instalacji Steama: natywna (`~/.local/share/Steam`, `~/.steam/root`),
  Flatpak (`~/.var/app/com.valvesoftware.Steam`), Snap.
- Biblioteki z `steamapps/libraryfolders.vdf`; biblioteki niedostępne (odmontowany
  dysk) są pokazane razem z listą gier, które Steam tam zapisał.
- Gry z `appmanifest_<appid>.acf`: nazwa, `installdir`, `StateFlags`, `SizeOnDisk`.
- Dla każdej gry: `common/<installdir>`, `compatdata/<appid>`, `shadercache/<appid>`
  — we wszystkich bibliotekach, nie tylko w tej, w której jest gra.
- Wersja Protona zapisana w prefixie (`compatdata/<appid>/version`).
- Mount i filesystem każdej ścieżki z `/proc/self/mountinfo` (z subvolume Btrfs),
  wolne miejsce z `statvfs`.
- Rozmiary: zajęte bloki (`st_blocks`), bez podążania za symlinkami, bez wychodzenia
  poza filesystem, z deduplikacją hardlinków. Na CoW-FS opis mówi wprost, że
  współdzielone extenty są liczone przy każdym pliku.
- Klasyfikacja wpisów, których nie da się powiązać z zainstalowaną grą — bez
  fałszywych alarmów dla:
  - skrótów spoza Steama (AppID ≥ 2³¹, z binarnego `userdata/*/config/shortcuts.vdf`),
  - narzędzi instalowanych jak gry (Proton, Steam Linux Runtime, Steamworks Common
    Redistributables 228980),
  - `compatdata/0` (wewnętrzny prefix Steama),
  - gier zapisanych w niedostępnej bibliotece.
- Pozostałości: prefix/cache w innej bibliotece niż gra (Steam używa tego obok gry),
  katalog w `common/` bez manifestu, prefix/cache gry, która nie jest zainstalowana.
- Widoki: Mapa (dysk → biblioteka → gra → elementy), Tabela (płaska, sortowalna),
  Problemy. Filtry: biblioteka, filesystem, stan, tekst.
- CLI: `cairn --report [--json]`.

### 0.2 — punkty przywracania

Jeden backend „punkt przywracania katalogu”, używany przez prefixy (0.2) i warianty
katalogu gry (0.4). Kolejność metod:

1. **Reflink** (`FICLONE` / `copy_file_range`) — Btrfs, XFS, bcachefs, OpenZFS ≥ 2.2
   z block cloning. Natychmiastowy, CoW, bez roota. Metoda domyślna.
2. **Natywny snapshot** — tylko gdy katalog już jest subvolume Btrfs / datasetem ZFS.
   CAIRN nie zamienia katalogów w subvolume.
3. **Zwykła kopia** — pozostałe filesystemy, z ostrzeżeniem o rozmiarze.

Punkt przywracania prefixu zapisuje wersję Protona (`version`, `config_info`).
Restore przy innej wersji Protona niż obecna daje ostrzeżenie.

Restore tylko po potwierdzeniu i po sprawdzeniu, czy prefix jest wolny:
`/proc/*/environ` (`WINEPREFIX`, `STEAM_COMPAT_DATA_PATH`), `wineserver`, proces Steama.

Rejestr operacji i błędów w SQLite.

**Stan (0.2.0):** zrobione — reflink z automatycznym przejściem na zwykłą kopię
(per plik), punkty w `$XDG_DATA_HOME/cairn/restore-points` albo
`<biblioteka>/.cairn/restore-points`, restore przez kopię obok prefixu
i zamianę `RENAME_EXCHANGE` po automatycznym punkcie „przed restore”, blokada
gdy gra działa, ostrzeżenie o innej wersji Protona, usuwanie punktu na żądanie,
dziennik w `operations.sqlite`. Pomiar na prefixie Diablo IV (363 MiB, 724 pliki):
punkt 38 ms, restore 153 ms, 0 B dodatkowego miejsca na Btrfs.

Nie zrobione: natywny snapshot. Prefix praktycznie nigdy nie jest osobnym
subvolume, a usunięcie snapshotu bez roota wymaga opcji montowania
`user_subvol_rm_allowed`; reflink daje ten sam efekt bez tych warunków.

### 0.3 — Proton i telemetria (panel tylko do odczytu + jawne akcje)

- Aktualny Proton gry z `config/config.vdf` (`CompatToolMapping`).
- Tier i link ProtonDB (zrzuty danych, licencja ODbL) — z datą i źródłem. Brak
  danych = brak rekomendacji.
- Lokalna historia „działało na wersji X” z punktów przywracania i sesji.
- Zmiana wersji Protona tylko przy zamkniętym Steamie (inaczej Steam nadpisze
  `config.vdf`), z podglądem zmiany.
- Czas gry z `userdata/*/config/localconfig.vdf`; frametime z logów CSV MangoHud,
  jeśli istnieją. Bez logów aplikacja nie pokazuje pomiaru.
- Ulubione prefixy.

**Stan (0.3.0):** zrobione:
- Mapa nazw narzędzi z `appinfo.vdf` (app 891390, np. `proton_11` → Proton 11.0-3) oraz własnych narzędzi
  z `compatibilitytools.d`. Kolumna „Runs with” pokazuje ustawienie per gra, domyślne albo „native”.
  Jeśli ustawione narzędzie nie jest zainstalowane, trafia to do Problemów.
- Zmiana wersji Protona dotyka tylko pola `name` jednego wpisu w `config.vdf`; reszta pliku zostaje
  bajt w bajt. Przed zapisem robiona jest kopia w `config-backups/`, a przy działającym Steamie
  zmiana jest odrzucana. Operacja trafia do dziennika.
- ProtonDB (endpoint `reports/summaries/<appid>.json`) jest domyślnie wyłączone i odpytywane tylko
  na żądanie. Wyniki są cache'owane w SQLite razem z datą. Przy pewności low/inadequate albo poniżej
  5 raportów aplikacja nie podaje werdyktu.
- Czas gry per użytkownik z `localconfig.vdf`, ze źródłem i datą zapisu pliku.
- Logi MangoHud z `output_folder` (i folderów dodanych w Ustawieniach). Statystyki to średni frametime,
  mediana, średnie FPS, 1% i 0.1% low. Jeśli MangoHud zapisał `_summary.csv`, liczby pochodzą z niego
  (z każdej klatki); w przeciwnym razie z próbek, z jawną adnotacją, że lowy są przybliżone.
  Sesje są dopasowywane do gier po nazwie, katalogu instalacji albo `.exe` w środku.
- Ulubione prefixy w SQLite, filtr „Favourite prefixes” i skrót „Open drive C:”.

Nie zrobione: historia „działało na wersji X”. Wymaga zapisu sesji z wersją Protona,
czego żadne lokalne źródło dziś nie daje.

### 0.4 — przeglądarka prefixu i warianty gry

- Przeglądarka prefixu w stylu `C:\` (dosdevices, wyszukiwanie, podstawowe operacje).
- Warianty katalogu gry jako punkty przywracania z backendu 0.2: wariant czysty
  i nazwane warianty. Przełączanie przez zamianę katalogu (rename) na tym samym
  filesystemie — Steam zawsze widzi zwykły katalog, nie symlink.
- Alternatywa do zbadania: overlay na czas gry przez wrapper w opcjach uruchamiania
  (`cairn-run %command%` + `fuse-overlayfs`).
- Wykrywanie aktualizacji Steama (zmiana `buildid` w manifeście) względem wariantu.

**Stan (0.4.0):** zrobione:
- Przeglądarka prefixu: dyski z `pfx/dosdevices`, pasek adresu w ścieżkach Windows (bez rozróżniania
  wielkości liter), skróty do Documents, Saved Games, AppData itd., wyszukiwanie bez wchodzenia
  w linki dysków. Zmiany są dozwolone tylko wewnątrz prefixu: nowy folder, zmiana nazwy,
  kopiowanie plików do środka bez nadpisywania, usuwanie do kosza. Wszystko trafia do dziennika.
  Programy Windows (.exe, .bat, .msi…) nie są uruchamiane z przeglądarki.
- Warianty gry: pierwszy wariant to nazwane bieżące pliki (bez kopii), kolejne to reflinkowe kopie
  w `<biblioteka>/.cairn/variants/<appid>/data-<id>`. Przełączenie to `RENAME_EXCHANGE`
  i rename z dziennikiem w `variants.json`. Przerwane przełączenie jest dokańczane przy następnym
  otwarciu, rozpoznane po numerze i-węzła.
- Blokady: gra uruchomiona (cwd, exe, argumenty, także ścieżki `Z:\` z Wine), Steam zajęty grą
  (`StateFlags` ≠ 4), inny filesystem albo subvolume Btrfs (rename niemożliwy).
- Ostrzeżenia o buildzie: żywy wariant starszy niż aktualizacja Steama, przełączenie na wariant
  z innego buildu.
- Pomiar na kopii Barony (13 904 pliki, 1,3 GiB): kopia wariantu 442 ms, przełączenie 1 ms,
  0 B dodatkowego miejsca na Btrfs.

Nie zrobione: overlay `fuse-overlayfs` na czas gry. Swap folderów wystarcza i nie wymaga wrappera
w opcjach uruchamiania.

### 0.5 — wygląd i platformy

- Motywy jak w B.LAIR_QT i HOARD. „Native” zachowuje styl i paletę pulpitu, a pozostałe to palety
  nakładane na systemową (te same 20 schematów co w B.LAIR_QT). „Custom” to `theme.json` w formacie
  B.LAIR_QT. Przełączanie działa na żywo: kolory oznaczeń (pozostałości, przygaszone wiersze)
  są liczone z bieżącej palety przy rysowaniu.
- Platforma gry z `oslist` w `appinfo.vdf`: „Linux native”, „Windows (Proton)” albo „Windows (Proton,
  Linux build exists)”, gdy gra ma wersję linuksową, a w Steamie wymuszono Protona. Kolumna, filtr
  i licznik na pasku stanu.

### 0.6 — widok biblioteki

- Zakładka „Library”: siatka okładek jak w bibliotece Steama, z suwakiem rozmiaru i sortowaniem
  (nazwa, rozmiar, czas gry). Na okładkach są oznaczenia: Linux/Proton, ★ ulubiony prefix,
  „Leftovers”, „Proton missing”, „Not installed”. Pod okładką: nazwa, rozmiar na dysku i czas gry.
  Filtry z paska działają także tutaj.
- Okładki pochodzą najpierw z własnych grafik użytkownika (`userdata/*/config/grid`), potem z cache
  Steama (`appcache/librarycache`, stary i nowy układ). Brakujące można pobrać na żądanie z serwera
  obrazów Steama: opcja domyślnie wyłączona, przy pierwszym użyciu jest pytanie o zgodę, a wysyłany
  jest tylko AppID. Pobrane okładki trafiają do `~/.cache/cairn/covers`.
- Panel szczegółów po prawej stronie, z banerem gry. Dane gry są w blokach zamiast w tabeli.
- Filtry w osobnym rzędzie paska. Kolumny tabeli można ukrywać prawym przyciskiem na nagłówku.
  Menu kontekstowe ma pozycję „Show in Steam” (`steam://nav/games/details/<appid>`).

Czcionki (More → Font…): czcionka interfejsu (rodzina i rozmiar) oraz osobna czcionka stałej
szerokości dla ścieżek. Domyślnie obie biorą się z pulpitu. Zmiany widać od razu w całym oknie,
a Anuluj przywraca poprzednie. Wysokość podpisów w siatce dopasowuje się do czcionki.

### 0.8 — kopie zapisów gier

Niezależnie od Steam Cloud, także dla gier spoza Steama.
- Skąd: foldery użytkownika w prefixie Protona gry (Documents, Saved Games, My Games,
  AppData/Roaming, Local, LocalLow; bez folderów Windows i Wine: Temp, Microsoft, D3DSCache,
  Music…), lokalna kopia Steam Cloud (`userdata/<konto>/<appid>`), propozycje dla gier natywnych
  (`~/.local/share`, `~/.config`, unity3d, godot — domyślnie odznaczone, bo to zgadywanie po nazwie)
  i foldery dodane ręcznie. Gry spoza Steama: skróty Steama z prefixem i gry dodane z nazwy.
  Odinstalowane gry z pozostałym prefixem też są na liście (np. zapisy ELDEN RING).
- Kopia: `<cel>/<klucz gry>/<data>/backup.json` + `data/<n>/`, reflink gdzie się da, pomijana
  gdy odcisk plików (ścieżki, rozmiary, czasy) się nie zmienił. Cel wybierany (np. inny dysk).
  Opcjonalnie: trzymaj N ostatnich, kopia przy starcie, co N godzin. Kopie „przed przywróceniem”
  nie są usuwane automatycznie.
- Przywracanie: blokada, gdy gra działa; najpierw kopia obecnego stanu; każdy folder budowany obok
  i podmieniany jednym rename; usunięty folder wraca. Ostrzeżenie o Steam Cloud przy grach Steama.
- Na danych użytkownika: 69 gier, zapisy znalezione w 37, wyszukiwanie 0,3 s.

Poprawki w tej wersji: łańcuchowe `.arg()` z tekstem mogącym zawierać `%`; plakietka
„Leftovers” tylko przy niepustych pozostałościach; wyciek przy pobieraniu okładek; środowisko
Steam Linux Runtime ustawione dla gry bez wersji linuksowej jest zgłaszane jako problem i nie
zmienia oceny platformy.

### 0.9 — mniej kokpitu, więcej podpowiedzi

- Tryb prosty domyślnie: Przegląd, Biblioteka, Zapisy, Telemetria. Mapa, Tabela, Punkty
  przywracania, Warianty, Problemy i Dziennik pod „Pokaż wszystkie narzędzia”.
- Przegląd: karty z liczbą i przyciskiem — pozostałości (bezpieczne jednym kliknięciem),
  zapisy bez kopii, gry z nieuruchamialnym Protonem, wolne miejsce na dyskach, niedostępne
  biblioteki, brakujący folder logów MangoHud.
- Sprzątanie z podpowiedzi: lista z powodem i rozmiarem, bezpieczne zaznaczone (cache, niedokończone
  pobrania, puste foldery, druga kopia gry razem z jej nieaktualnym manifestem), prefixy z możliwymi
  zapisami odznaczone i — jeśli zaznaczone — z automatyczną kopią zapisów przed usunięciem. Kosz albo
  trwałe usunięcie; tylko wewnątrz folderów Steama; pomijane, gdy gra działa, a drugie kopie gier —
  gdy działa Steam. Nic nie dzieje się bez potwierdzenia.
- Zapisy jednym kliknięciem z panelu gry: „Kopia zapisów”, „Przywróć ostatnie zapisy” i przełącznik
  „Kopiuj zapisy po zamknięciu gry” (sprawdzanie co minutę, kopia tylko gdy coś się zmieniło).
- Panel gry: przyciski zamiast linków (kopia zapisów, punkt przywracania, Proton, C:\, Steam,
  folder, ścieżka).
- Telemetria jako wykresy rysowane QPainterem w kolorach motywu, z animacją i podpowiedziami:
  kafelki, najczęściej grane z okładkami, oś czasu ostatniego grania, czas klatki sesji MangoHud
  z linią średniej i 1% low, histogram FPS. Tabele pod przyciskiem.

### 0.9.1 — poprawki

- Wersja linuksowa wykrywana także z opcji uruchomienia i depotów (BG3, Deadlock, IXION, OMORI…);
  znika fałszywe „Złe narzędzie” dla BG3 ze Steam Linux Runtime.
- Problemy mają stały kod (`proton-missing`, `wrong-tool`, …); Przegląd nie dopasowuje już po
  przetłumaczonym tekście.
- Gry z wersją linuksową: folder w `~/.local/share` itd. o dokładnie tej nazwie jest od razu
  zaznaczony jako zapisy (BG3 natywnie trzyma je w `~/.local/share/Larian Studios/Baldur's Gate 3`).
- Kopia w tle nie blokuje już wątku GUI i jest przerywana przy zamknięciu okna.
- Menu pod prawym przyciskiem gry: kopia zapisów teraz, przywróć ostatnie, przełącznik
  „Kopiuj zapisy po zamknięciu gry”, Zapisy…; przejścia do ukrytych zakładek pokazują je.
- Pakiet nie wymienia już MangoHud w zależnościach.

### 0.10 — usługa w tle, znane miejsca zapisów, własny pomiar klatek

- **Usługa w tle:** `cairn --watch` bez okna robi to, co zakładka Zapisy przy otwartym oknie:
  raz na minutę sprawdza gry z automatyczną kopią i kopiuje zapisy po ich zamknięciu, plus
  kopia co N godzin. Jednostka systemd (`cairn-watch.service`, użytkownika) i skrypt OpenRC
  (`/etc/user/init.d/cairn-watch`, OpenRC 0.60+); przełącznik w Opcjach kopii. Tylko jeden
  obserwator naraz (QLockFile w `$XDG_RUNTIME_DIR`); okno ustępuje, gdy usługa działa.
  Powiadomienia przez `notify-send` (wyłączalne). Baza SQLite ma busy_timeout, bo dzielą ją
  dwa procesy.
- **Gry dodane ręcznie** mają program (lub folder): uruchomienie rozpoznawane po
  `/proc/*/exe`, pierwszym argumencie (także ścieżce Windows z Wine) i `comm`.
- **Manifest Ludusavi** (z PCGamingWiki, ~22 700 gier z zapisami) pobierany tylko na żądanie
  do `~/.local/share/cairn/ludusavi-manifest.yaml`; własny parser podzbioru YAML (~0,2 s).
  Rozwijane `<base>`, `<home>`, `<win*>`, `<xdg*>`, `<root>`, `<storeUserId>`; filtry `when`
  (os, store); glob `*`, `?`, `**`, w prefiksie bez rozróżniania wielkości liter. Znane miejsca
  idą pierwsze; zgadywane foldery zostają, ale wyłączone, a zgadywany folder zawierający znane
  miejsce znika. Folder z tagiem config zawierający folder save nie ukrywa go (Skyrim).
  `<folder>/*.sav` staje się folderem; pliki obok plików gry zostają pojedynczo; nigdy cały
  folder gry. Źródłem zapisu może być pojedynczy plik (kopia, odcisk, przywracanie).
- Kopie „przed sprzątaniem” i „przed przywróceniem” nie liczą się w Przeglądzie jako kopie
  zapisów; gry, po których zostały tylko kopie, są dalej w zakładce Zapisy.
- `cairn --list-saves [--save-manifest plik]`: lista gier i folderów, które poszłyby do kopii.
- **MangoHud usunięty.** Własna warstwa Vulkan `VK_LAYER_CAIRN_frames` (`libcairn_frames.so`,
  implicit, włączana tylko przez `CAIRN_FRAMES=1`): przy każdym `vkQueuePresentKHR` zapisuje
  czas od poprzedniej klatki do `~/.local/state/cairn/frames/<appid>_<program>_<czas>_<pid>.csv`
  (AppID z `SteamAppId`). Każda klatka, więc 1% i 0,1% low są dokładne; wykres dostaje
  najwolniejszą klatkę z każdego odcinka. Sesje krótsze niż 10 s (launchery) pomijane.
  Działa dla Vulkan, DXVK i VKD3D-Proton; nie dla OpenGL ani gier 32-bitowych.
- Tłumaczenia: duński, niemiecki, rosyjski (obok polskiego), z kontrolą placeholderów i tagów.
- Sprzątanie przy działającym Steamie: drugie kopie gier (z manifestem) są zablokowane z
  wyjaśnieniem i przyciskiem „Sprawdź ponownie”; Przegląd pokazuje, ile zwolni się po zamknięciu
  Steama.

### 0.11 — wydajność w stylu panelu sterownika GPU

- Zakładka Telemetria ciemna z czerwonym akcentem (niezależnie od motywu), u góry dwie strony:
  **Wydajność** i **Gry**.
- **Wydajność:** karty (wartość, wykres ostatniej minuty, min/śr/maks) i duży wykres wybranej
  karty za ostatnie 1/5/15 min; próbkowanie co 0,5–5 s, tylko gdy strona jest widoczna.
  FPS, czas klatki i 1% low gry nagrywanej teraz (czytane na bieżąco z logu warstwy, która
  zapisuje co sekundę); GPU: obciążenie, taktowanie rdzenia i VRAM, temperatura, moc, VRAM,
  wentylator (amdgpu/i915 z sysfs, NVIDIA przez NVML ładowane `dlopen`); CPU: obciążenie,
  najbardziej obciążony rdzeń, taktowanie, temperatura (k10temp/zenpower/coretemp); RAM.
  Przycisk Nagrywaj zapisuje każdą próbkę do CSV.
- Laptop: uśpiona (runtime-suspended) karta nie jest czytana, bo odczyt by ją obudził; NVML
  jest zwalniane po 10 próbkach bezczynności, żeby karta mogła znowu zasnąć.
- Podczas nagrywanej gry metryki zapisują się obok jej logu klatek
  (`~/.local/state/cairn/metrics/<log klatek>.metrics.csv`) — przez usługę `cairn --watch`,
  a gdy jej nie ma, przez okno. Sesja w zakładce Gry pokazuje je pod czasem klatek
  (karta, która była najbardziej obciążona).
- Filtr platformy (Linux / Windows-Proton) widoczny i działający tylko w zakładce Biblioteka.

### 0.12 — każda gra monitorowana, prostszy wygląd

- **Każda uruchomiona gra jest nagrywana** (usługa `cairn --watch`, a bez niej okno): gry Steama
  rozpoznawane po `SteamAppId`/`SteamGameId` w środowisku procesów (skróty spoza Steama też),
  gry dodane ręcznie po programie. Dla każdego uruchomienia log metryk co 1 s
  (`<appid>_<program>_<czas>.metrics.csv`); sprawdzanie /proc co 5 s (~10 ms). Program gry to
  `.exe` albo program z `steamapps/common`, nie pomocnicy Steama i Wine. Przełącznik
  `monitor/everyGame`.
- **Czasy klatek każdej gry:** od 0.17.3 plik `~/.config/cairn/frames-every-game`, czytany przez
  warstwę (wcześniej `~/.config/environment.d/60-cairn-frames.conf`; patrz 0.17.3); warstwa nagrywa
  wtedy tylko procesy ze `SteamAppId`/`SteamGameId`. Działa od następnego uruchomienia gry.
- Sesje w Telemetrii łączą log klatek z logiem metryk (ta sama gra, nakładający się czas); uruchomienia
  bez klatek też są sesjami.
- **Ustawienia → Usługa w tle**: usługa, nagrywanie każdej gry, klatki każdej gry, powiadomienia,
  polecenie ręczne. Strona Wydajność pokazuje, kto nagrywa.
- **Gry** bez tabel: wyszukiwanie, sortowanie (czas gry, ostatnie 2 tygodnie, ostatnio grane, nazwa,
  średnie FPS, nagrane uruchomienia), filtr (zainstalowane, Linux, Proton, nagrane, grane ostatnio),
  liczba (12/25/50/wszystkie).
- **Telemetria zgodna z motywem**; dawny wygląd jako motyw „Ember”.
- **Prostszy widok:** wyszukiwarka, filtry i panel szczegółów tylko przy listach (Biblioteka, Mapa,
  Tabela, Problemy); „Zatrzymaj pomiar” tylko w trakcie; krótki pasek stanu; Zapisy z menu „⋯” dla
  rzadszych akcji i podpowiedzią zamiast pustych tabel; cieńsze paski dysków; Wydajność w prostym
  widoku pokazuje 8 głównych kart, reszta pod „Wszystkie pomiary”.

### 0.13 — dwie usługi, nazwy gier

- Usługi rozdzielone: **cairn-watch** (`cairn --watch`, kopie zapisów) i **cairn-monitor**
  (`cairn --monitor`, nagrywanie uruchomień gier), każda z własną blokadą i jednostką
  systemd/skryptem OpenRC. Na Przeglądzie dwie karty z przełącznikiem włącz/wyłącz działającym od
  razu i stanem (włączona przy logowaniu, działa teraz, uruchomiona ręcznie); to samo w Ustawieniach
  i Opcjach kopii.
- Gry, których Steam nie ma już w `appinfo.vdf` (pokazywane jako „AppID …”): na żądanie nazwy ze
  sklepu Steama (`appdetails`, tylko AppID, po jednym co 0,4 s), trzymane w `app_names`; gry
  usunięte ze Steama oznaczone.
- Sortowanie po nazwie usunięte z Gier (czas gry w kolejności alfabetycznej nic nie mówi).
- Wykresy kart Wydajności na stałej osi ostatnich 60 s i z równym, delikatnym wypełnieniem (skoki
  obciążenia GPU nie robią się już pełnymi klinami).
- Filtr Linux/Proton w Grach dostaje listę platform po jej policzeniu (wcześniej pusty po pierwszym
  skanie).

### 0.14 — zakładki Graj i Logi gier

- **Graj:** „Graj dalej” (4 ostatnio grane jako bannery z pamięci podręcznej Steama), siatka
  wszystkich gier (zainstalowane gry Steama, skróty spoza Steama, gry dodane ręcznie; sortowanie:
  ostatnio grane, najwięcej grane, A–Z; wyszukiwanie), panel gry z obrazem hero i logo, czasem gry,
  platformą i przyciskiem Graj. Gry Steama i skróty: `steam://rungameid/<id>` (skróty z 64-bitowym
  ID). Gry dodane ręcznie: natywnie, `.exe` przez umu-run, a bez niego przez Wine; opcjonalnie
  z `CAIRN_FRAMES=1`. Działające gry oznaczone (sprawdzanie co 5 s, gdy zakładka jest widoczna).
- **Logi gier:** logi Protona (`steam-<appid>.log` w katalogu domowym i w
  `~/.local/state/cairn/proton-logs`), DXVK/VKD3D (`*_d3d11.log`, `*_dxgi.log`, … do trzech
  folderów w głąb gry), Steama (compat, gameprocess, content, console, shader, cloud) i usług
  CAIRN (journalctl albo plik logu OpenRC). Podgląd ostatnich 8 MB (całość na życzenie), kolory
  poziomów, filtr „tylko błędy”/„ostrzeżenia i błędy”, wyszukiwanie. Dla logu Protona podsumowanie:
  wersja, liczby, brakujące DLL, awarie, błędy grafiki, najczęstsze inne błędy (adresy ukryte, żeby
  powtórzenia liczyły się raz). Przełącznik „każda gra” zapisuje
  `~/.config/environment.d/61-cairn-proton-log.conf` (PROTON_LOG=1, PROTON_LOG_DIR).
- Zakładka „Log” (historia działań CAIRN) nazywa się teraz „Historia”.

### 0.15 — Biblioteka z Graj/Zarządzaj, poprawki błędów

- Zakładka Graj połączona z Biblioteką: „Graj dalej” nad siatką okładek; panel boczny wybranej gry
  ma strony **Graj** (obraz hero, przycisk Graj, rozmiar, sposób uruchamiania, stan kopii zapisów,
  ostatnie nagrane uruchomienie) i **Zarządzaj** (dotychczasowe szczegóły i akcje). W Bibliotece
  domyślnie Graj (zapamiętywane), w Mapie i Tabeli Zarządzaj. Gry dodane ręcznie uruchamia przycisk
  Graj w Zapisach.
- **Warianty:** odzyskiwanie przerwanego przełączenia, któremu nie udał się drugi `rename`, nie
  usuwa już dziennika i nie pisze „nic nie zmieniono” — zostawia dziennik, oznacza zestaw jako
  `pending`, pokazuje, co jest w folderze gry, i blokuje inne zmiany do czasu dokończenia; błąd zapisu
  indeksu po dokończeniu też zostawia dziennik.
- **Odcisk zapisów:** oprócz rozmiaru i mtime liczy się ctime i i-węzeł (mtime da się cofnąć,
  ctime nie), więc podmiana treści o tym samym rozmiarze z zachowanym czasem nie umyka kopii.
  Jednorazowo po aktualizacji każda gra dostanie jedną dodatkową kopię (zmiana formatu odcisku).
- **Sprzątanie:** manifest drugiej kopii jest usuwany także wtedy, gdy folder zniknął wcześniej;
  przed usunięciem sprawdzane jest, że to `steamapps/appmanifest_<id>.acf` tej samej biblioteki;
  nieudane usunięcie manifestu to błąd, nie sukces.
- **Usługi:** sprawdzanie, czy usługa działa, tylko czyta blokadę (PID i czy proces żyje) zamiast ją
  brać — wcześniej usługa startująca w tej samej chwili mogła uznać, że inna już działa, i wyjść
  z kodem 0 (systemd jej nie wznawiał). Usługi czekają na blokadę do 5 s.
- **Kopie automatyczne w oknie:** gra zamknięta w trakcie innej kopii w tle trafia do kolejki zamiast
  przepaść; ręczne „Skopiuj wszystkie” w tym czasie mówi, że trwa kopia.
- Nieudane sprzątanie niedokończonej kopii przy zapisie `backup.json` i przy przywracaniu jest
  zgłaszane z miejscem, gdzie została.

### 0.15.1 — poprawki

- Gra dodana ręcznie z programem w folderze współdzielonym (`/usr/bin`, inny folder z PATH, katalog
  domowy, `/`) nie jest już „zawsze uruchomiona”: proces w takim folderze nic o grze nie mówi, liczy
  się tylko nazwa programu. Wcześniej automatyczna kopia po zamknięciu nigdy nie startowała, a monitor
  nagrywał bez końca.
- Folder zapisów będący dowiązaniem (np. na inny dysk) jest kopiowany z miejsca, na które wskazuje,
  i tam przywracany; dowiązanie zostaje. Wcześniej kopia kończyła się błędem „nie jest folderem”,
  a przywracanie podmieniłoby dowiązanie na folder.
- „Graj dalej” znajduje grę także wtedy, gdy wyszukiwanie lub filtr platformy ją ukrywa (czyści je).

### 0.15.2 — poprawki

- Kopia i przywracanie zapisów jednej gry nie biegną naraz: blokada w `<magazyn>/.locks/<klucz>.lock`
  (także między oknem a usługą cairn-watch); kopia zrobiona w trakcie podmiany folderów miałaby po
  połowie z każdego. Kopia bezpieczeństwa przed przywracaniem bierze tę samą blokadę bez czekania na
  siebie. Druga operacja czeka do 60 s, potem zgłasza błąd.
- Przywracanie zapisów sprawdza też folder instalacji gry i program gry dodanej ręcznie: gra
  natywna (bez prefiksu) działająca w tle wcześniej nie blokowała przywracania.
- Podsumowanie logu Protona składane jednym `arg()` (nazwa z logu z „%2” psuła liczby).

### 0.16 — przenoszenie gier, porównanie Protonów

- **Przenoszenie gry do innej biblioteki** (Zarządzaj → „Przenieś na inny dysk…”, menu gry): pliki
  gry, prefiks Protona, cache shaderów, zawartość Warsztatu oraz manifesty (`appmanifest`,
  `appworkshop`). Ten sam system plików: rename każdego folderu. Inny: kopia obok miejsca docelowego
  (`<nazwa>.cairn-moving`), potem rename na miejsce, na końcu usunięcie starej kopii. Dziennik
  `steamapps/.cairn-move-<appid>.json` w bibliotece docelowej, zapisany przed jakąkolwiek zmianą:
  przerwane w fazie kopiowania — cofnięte (stan nietknięty), później — dokończone; CAIRN proponuje to
  po skanie. Odmowa, gdy: Steam działa, gra działa, StateFlags ≠ 4 (aktualizacja itp.), gra ma
  warianty, coś z gry już jest w docelowej bibliotece, brak miejsca (z 5% zapasu), element to
  dowiązanie. Steam znajduje grę w nowej bibliotece po manifeście przy następnym starcie.
- **Proton A/B:** warstwa klatek i monitor gier zapisują `# tool=` (pierwszy element
  `STEAM_COMPAT_TOOL_PATHS`, który nie jest Steam Linux Runtime; bez niego „native”). Gry → wybrana
  gra: „Porównanie wersji Protona” (średnie FPS ważone długością uruchomień, 1% low, liczba
  uruchomień) i „Porównaj dwa uruchomienia” (A/B: FPS, 1% i 0,1% low, mediana czasu klatki, obciążenie,
  temperatura i moc GPU, obciążenie CPU, różnica w %, kolor lepiej/gorzej).

### 0.16.1 — poprawki po Alice: Madness Returns

- **Warstwa klatek 32-bit** (`/usr/lib32/libcairn_frames.so`, budowana z `-m32`, gdy kompilator
  umie): gry 32-bitowe pod Protonem (Alice: Madness Returns) nie miały czasów klatek. Ten sam manifest
  warstwy; każdy loader bierze bibliotekę swojej architektury.
- **Awaria warstwy w procesach 32-bit:** jej `vkGetInstanceProcAddr` podany loaderowi wskazywał na
  funkcję loadera o tej samej nazwie (interpozycja symboli) i warstwa wołała samą siebie bez końca.
  Teraz loader dostaje wewnętrzne (ukryte) funkcje, a biblioteka jest linkowana z `-Bsymbolic`.
- **Monitor gier:** pomocnicy Steam Runtime i Wine (`*-linux-gnu-capsule-*`, `pressure-vessel`,
  `srt-*`, `wine*`, …) nie są brani za grę; nowy log czeka do 30 s na właściwy program gry
  (`.exe` albo z `steamapps/common`). Usługa zna nazwy gier (z plików Steama), więc dziennik i logi
  mówią „Alice: Madness Returns”, nie nazwę pomocnika.
- **Wydajność:** gdy gra działa bez nagrywanych klatek, nagłówek mówi, że działa i że CPU/GPU są
  nagrywane, a FPS wymaga `CAIRN_FRAMES=1` — zamiast „Żadna gra nie jest nagrywana”.
- **Telemetria** wczytuje uruchomienia ponownie przy otwarciu zakładki (najwyżej co 20 s), więc
  właśnie zakończona gra pojawia się bez ponownego skanowania.

### 0.16.2 — poprawka

- Monitor gier: programy Windows z `windows/system32` i `syswow64` uruchamiane przez Wine
  (`lsass.exe`, `services.exe`, …) nie są brane za grę; program z folderu gry (`steamapps/common`)
  wygrywa z każdym innym `.exe`. Wcześniej trzecie uruchomienie Alice: Madness Returns dostało log
  nazwany `lsass.exe`.

### 0.16.3 — sprzątanie logów, odrzucanie problemów

- **Telemetria → Gry:** linia z miejscem zajmowanym przez nagrane uruchomienia (logi klatek, logi
  CPU/GPU, nagrania przyciskiem Nagrywaj) i **Wyczyść…**: uruchomienia starsze niż N dni (domyślnie
  30, zapamiętywane), wszystkie uruchomienia wybranej gry albo wszystko — z rozmiarem każdej opcji.
  Usuwa trwale (cel to zwolnić miejsce), po potwierdzeniu w oknie. Pliki zapisane w ostatnich 2 min
  (gra działa) zostają. **Usuń to uruchomienie** obok wyboru uruchomienia, z potwierdzeniem.
  Rdzeń (`deleteRecordings`) usuwa tylko pliki `.csv` leżące bezpośrednio w jednym z dwóch folderów
  CAIRN (ścieżki kanoniczne, bez dowiązań); resztę odrzuca.
- **Problemy:** przycisk **Odrzuć** (i klawisz Delete, menu kontekstowe), wielokrotne zaznaczanie,
  potwierdzenie. Odrzucone są pamiętane w bazie (`dismissed_problems`, klucz `problemKey`: kod,
  AppID, ścieżka — niezależny od języka) i nie wracają po ponownym skanowaniu; **Przywróć odrzucone
  (N)** przywraca wszystkie. Licznik w zakładce liczy tylko widoczne.
- **Wykresy procentowe** (użycie GPU/CPU w uruchomieniu) kończą się na 100 %, zamiast zaokrąglać
  zapas w górę do 200 %.

### 0.17.0 — przechowywanie logów, spadki wydajności, opcje uruchamiania

- **Przechowywanie nagranych uruchomień** (Telemetria → Gry, „Trzymaj uruchomienia”: na zawsze,
  7/14/30/90/365 dni; `telemetry/keepDays`). Usługa monitora gier usuwa starsze co godzinę (nie w
  trakcie nagrywania), okno — przy skanie i przy otwarciu strony. Nagrania z przycisku Nagrywaj
  zostają. Wybór krótszego okresu pyta, ile i co zostanie usunięte. Rdzeń: `pruneRecordings`.
- **Spadki wydajności** (`slowdownOf`/`slowdowns`): ostatnie uruchomienie gry z czasami klatek,
  ≥ 2 min, porównane z medianą do 5 wcześniejszych (co najmniej 2): średni FPS niższy o ≥ 15 % albo
  1% low o ≥ 25 %. Telemetria: linia „Ostatnio działały wolniej” z linkami do gier i ostrzeżenie
  przy wybranej grze; tekst podaje wartości, zmianę w % i zmianę Protona (narzędzie większości
  wcześniejszych uruchomień). Usługa monitora: 10 s po zakończeniu gry sprawdza uruchomienia
  zakończone w ostatnich 5 min i wysyła powiadomienie (raz na uruchomienie; opcja w ustawieniach
  usług, `telemetry/notifySlowdown`).
- **Opcje uruchamiania** (strona Graj, sekcja zwijana): przełączniki `CAIRN_FRAMES=1`,
  `PROTON_LOG=1`, `gamemoderun` (tylko gdy zainstalowany, albo by wyłączyć), `PROTON_ENABLE_WAYLAND=1`,
  `PROTON_ENABLE_HDR=1`, `PROTON_USE_WINED3D=1` (opcje Protona ukryte dla gier natywnych) i cała
  linia do edycji. Przełączniki zmieniają tylko swoje słowa: zmienne trafiają przed `%command%`
  (inna wartość tej samej zmiennej jest zastępowana), wrapper tuż przed `%command%`; same argumenty
  gry (bez `%command%`) przechodzą za `%command%`. Zapis do
  `userdata/<konto>/config/localconfig.vdf` (UserLocalConfigStore/Software/Valve/Steam/apps/<appid>/
  LaunchOptions) w miejscu, z kontrolą wyniku, tylko gdy Steam nie działa, po kopii w
  `~/.local/share/cairn/config-backups/localconfig-<konto>.vdf.<czas>`. Konta z loginusers.vdf,
  ostatnio używane pierwsze; wybór konta, gdy jest więcej niż jedno. Rdzeń: `launchopts.{h,cpp}`,
  test `tst_launchopts`.
- Strona Graj jest przewijana (QScrollArea).

### 0.17.1 — poprawki po przeglądzie

- **Opcje uruchamiania:** ponowne skanowanie nie kasuje niezapisanej edycji (te same konta → linia
  zostaje); nieudany zapis (np. Steam właśnie wystartował) zostawia wpisany tekst zamiast go
  wczytać od nowa; przed zapisem plik jest czytany ponownie i jeśli Steam zmienił opcje tej gry
  od odczytu, CAIRN pyta, zanim je zastąpi. HDR włącza też natywny Wayland, a wyłączenie Waylanda
  wyłącza HDR (Proton obsługuje HDR tylko ze sterownikiem Wayland). Konta: tylko foldery
  `userdata/<liczba>` (bez `0` i innych). „Bez zmian” zamiast komunikatu z pustą ścieżką kopii.
- **Spadki wydajności:** ostrzeżenie przy grze podaje datę uruchomienia, o które chodzi (krótkie
  uruchomienia nie liczą się, więc „ostatnie” mogło być starsze); linia z listą gier pokazuje tylko
  uruchomienia z ostatnich 14 dni.
- **Sprzątanie logów:** wynik („Usunięto N plików, zwolniono X”, „Uruchomienie usunięte”) zostaje w
  linii miejsca przez minutę, zamiast znikać przy ponownym wczytaniu uruchomień.
- **Problemy:** po odrzuceniu zaznaczenie jest czyszczone — wiersze przesuwają się, więc stare
  zaznaczenie wskazywałoby inne problemy (kolejne Odrzuć trafiłoby w nie).

### 0.17.2 — kolejny przegląd

- **HDR** ustawia `PROTON_ENABLE_HDR=1` i `DXVK_HDR=1`: Proton/Proton-GE czytają pierwszą,
  buildy, które ją usunęły (proton-cachyos), drugą. Przełącznik z kilkoma zmiennymi jest włączony
  tylko, gdy są wszystkie; wyłączenie usuwa wszystkie.
- **Usuń to uruchomienie** nie usuwa logu CPU/GPU, który należy też do innego uruchomienia (jeden log
  metryk może obejmować dwa logi klatek: launcher i grę) — znika dopiero z ostatnim.
- **Wyczyść… → każde uruchomienie gry** obejmuje też logi bez AppID w nazwie, przypisane do gry po
  nazwie programu (wcześniej liczyły się tylko nazwy `<appid>_…`).
- Ponowne wczytywanie uruchomień: wiele próśb w trakcie odczytu daje jeden kolejny odczyt, nie
  łańcuch.
- Spadki wydajności: „wcześniej z” przy remisie narzędzi wskazuje ostatnio używane (zamiast
  przypadkowego z kolejności tablicy mieszającej).

### 0.17.3 — telemetria poza KDE Plasma

- **Przyczyna:** „czasy klatek każdej gry” były zmienną sesji w `~/.config/environment.d`. Ten plik
  czyta menedżer systemd; programom przekazują go tylko sesje, które biorą środowisko z systemd
  (KDE Plasma, GNOME, uwsm). W labwc, Wayfire, Niri, Window Makerze czy samym Hyprlandzie Steam nie
  dostawał `CAIRN_FRAMES=1`, a manifest warstwy miał `enable_environment` na tej zmiennej — gry nie
  miały czasów klatek (sprawdzone w labwc: systemd ma zmienną, sesja nie).
- **Teraz:** manifest warstwy nie ma `enable_environment` (zostaje `disable_environment`
  `DISABLE_CAIRN_FRAMES=1`); warstwa decyduje raz na proces: `CAIRN_FRAMES=1` jak dotąd (opcje
  uruchamiania, gry dodane ręcznie; ze starym `CAIRN_FRAMES_GAMES_ONLY=1` tylko gry Steama), a bez
  niej — gra Steama (`SteamAppId`/`SteamGameId` ≠ 0) i istnieje `~/.config/cairn/frames-every-game`.
  Program, którego nie nagrywa, dostaje `vkQueuePresentKHR` następnej warstwy (warstwa nie liczy
  jego klatek). Sprawdzone bez okna programem tworzącym instancję i urządzenie (64 i 32 bit): gra przy
  włączonej opcji → przez warstwę; to samo bez opcji, inny program, stara zmienna bez gry → z pominięciem.
- **Migracja:** okno i usługi przy starcie zamieniają stary plik environment.d na nowy plik opcji.
- **Logi Protona dla każdej gry** zostają zmienną sesji (Proton czyta tylko swoje zmienne): zakładka
  Logi gier mówi, gdy ta sesja jej nie dostała, i wskazuje opcje uruchamiania gry, które działają
  wszędzie.

### 0.17.4 — spokojniejsza telemetria w widoku podstawowym

- **Gry (widok podstawowy):** uruchomienie to jedna linia **FPS w czasie** (`readFpsOverTime`:
  odcinki równego czasu, ≥ 1 s, do 300 punktów) z linią średniej, pod nią „**116 FPS** średnio ·
  1% low 12 · grano 3,8 h” i jedna linia średnich CPU/GPU/VRAM. Histogram FPS, sześć wykresów
  systemu, tabela A/B i „Kopiuj opcję uruchamiania” są pod przyciskiem **Szczegóły**
  (`telemetry/details`, zapamiętywany); widok zaawansowany ma je zawsze. Porównanie Protonów w
  podstawowym tylko, gdy gra ma uruchomienia na co najmniej dwóch narzędziach (bez tabeli A/B).
- **Wydajność (widok podstawowy):** karty bez stopki min/śr/max (ma ją duży wykres), nagłówek
  „Żadna gra nie działa.” zamiast instrukcji z `CAIRN_FRAMES=1` (jest w podpowiedzi), przycisk
  Logi pod „Wszystkie metryki”.
- **Wykresy (oba widoki):** oś czasów klatek kończy się przy max(3 × mediana, 1,3 × 90. percentyl)
  punktów wykresu, gdy są wyższe wartości — kilkusekundowe pauzy (alt-tab, ładowanie) rysują się
  przy górnej krawędzi zamiast spłaszczać resztę (wcześniej oś do 20 000 ms); linia odniesienia
  ponad taką osią jest pomijana. Długie serie CPU/GPU są uśredniane do 600 punktów (`thinned`).
  Etykiety osi czasu: tyle, ile się mieści (2–5), bez nakładania.

### 0.17.5 — układ okna po ocenie interfejsu

- **Przegląd:** ikona w nagłówku karty ma stałe 22 px (niektóre motywy ikon zwracały obraz
  szerokości ~600 px: tytuły lądowały przy prawej krawędzi, siatka wychodziła poza okno z
  poziomym paskiem przewijania). Karta bez ikony w motywie nie ma pustego miejsca. Tło karty:
  `alternate-base`, a gdy motyw daje mu kolor okna — odcień jaśniejszy (ciemne) lub ciemniejszy
  (jasne). Nagłówek „58 gier · 3 biblioteki” (zamiast „w %1 bibliotekach”, które nie odmieniało
  liczby).
- **Minimalna szerokość okna:** z ~1760 px do ≤ 940 px we wszystkich pięciu językach (mierzone
  offscreen, oba widoki). Pasek „Kontynuuj grę” pokazuje tyle kafelków (≥ 200 px), ile się mieści;
  podsumowanie na pasku stanu jest ucinane przy krawędzi (całość w podpowiedzi); zawijane etykiety
  obok przycisków (logi, problemy, tytuł zapisów) nie poszerzają strony; Logi gier: „Pokaż cały
  log” obok szukania, folder i kosz rzędem niżej, „Pokaż wszystkie logi” pod licznikiem;
  Warianty: wybór gry nie rośnie z nazwą, Zmień nazwę / Usuń / Otwórz folder pod tabelą.
- **Angielska liczba mnoga:** `translations/cairn_en.ts` z samymi formami liczby mnogiej
  („1 game”, „58 games”, „8 library folders”), wypełniany przez `translations/en_plurals.py`
  (zdania z czasownikiem mają ręczną formę pojedynczą). Ładowany dla angielskiego i każdego
  języka bez własnego pliku.

### 0.18.0 — nawigacja z boku, mniej tekstu, jedna skala nagłówków

- **Pasek boczny zamiast rzędu zakładek:** lista stron po lewej (sam tekst — motyw ikon bywa
  czarny na ciemnym tle), codzienne strony na górze, w pełnym widoku pod nagłówkiem
  „NARZĘDZIA”: Mapa, Tabela, Punkty przywracania, Warianty, Problemy, Historia. Bieżąca strona
  ma znacznik w kolorze akcentu, jak pasek Graj | Zarządzaj; kolory z palety motywu, odświeżane
  przy jej zmianie. Szerokość listy według najdłuższej nazwy (liczba przy Problemach nie
  poszerza). `QTabWidget` zostaje, jego pasek jest ukryty (`syncNav`).
- **Nagłówek strony:** tytuł strony i okrągły „?”, gdy strona ma objaśnienie. Objaśnienia ze
  stopek Zapisów, Punktów przywracania i Wariantów oraz zdanie o `PROTON_LOG=1` z Logów gier są
  teraz za „?” (`helpText()`, `QWhatsThis`), nie zajmują miejsca na stronie. Panel szczegółów
  bez zaznaczenia: jedno zdanie zamiast dwóch akapitów. Link „Pokaż wszystkie narzędzia” na
  Przeglądzie znika, gdy narzędzia są już widoczne.
- **Skala nagłówków:** `Theme::heading(w, 1|2)` — 1,35× tytuł strony, 1,12× tytuł sekcji/karty
  (karty Przeglądu, „Kontynuuj grę”, sekcje Telemetrii, tytuły w Zapisach i Logach) zamiast
  sześciu różnych ręcznych powiększeń.
- **Szerokość:** minimum okna liczy się z bieżącej strony (ukryte strony mają poziomą politykę
  `Ignored`), więc pasek boczny nie podniósł minimum: ≤ 972 px we wszystkich językach (DE
  najszerszy, EN 790). Logi gier: lista logów ma co najmniej 300 px, kolumna „Zmieniony” pokazuje
  godzinę (dziś) albo datę, pełny znacznik w podpowiedzi.
- **Bez zmian:** nakładka FPS w grze (MangoHud) pozostaje poza zakresem — to decyzja o zakresie,
  nie wygląd.

### 0.18.1 — testy i poprawki po przeglądzie 0.17.5–0.18.0

- **Lista stron:** przebudowywana tylko, gdy zmieniają się strony lub ich nazwy (`m_navShape`);
  przełączenie strony tylko przesuwa zaznaczenie. Kliknięcie w liście przełącza stronę po
  zakończeniu sygnału listy (kolejka), więc lista nigdy nie jest czyszczona we własnym sygnale.
  Po zmianie czcionki szerokość listy liczona jest, gdy lista ma już nową czcionkę.
- **Czcionka a arkusze stylów:** widżety z własnym arkuszem stylów (lista stron, pasek
  Graj | Zarządzaj, „?”) nie przejmowały czcionki wybranej w Więcej → Czcionka… (zostawały przy
  starym rozmiarze); dostają ją teraz jawnie po każdej zmianie.
- **Przegląd:** stare karty usuwane przez `deleteLater` — przycisk, który wywołał przebudowę
  („Pokaż wszystkie narzędzia”, „Zrób kopię wszystkich zmienionych”), nie jest niszczony w
  trakcie własnego `clicked()`. Karty przebudowują się przy zmianie palety (odcień tła).
- **Nagłówki:** `Theme::heading` ustawia tylko grubość i rozmiar (rodzina czcionki dalej
  dziedziczona); `applyFont` przelicza wszystkie nagłówki do nowego rozmiaru.
- **Testy:** `tst_i18n` — angielska liczba mnoga („1 game”, „3 libraries”, „1 item was left as it
  is.”), formy w `cairn_en.ts` bez „(s)” i z tymi samymi `%n`/`%1`, PL/DE/RU/DA kompletne, z
  właściwą liczbą form i zgodnymi znacznikami. Cała suita (16) przechodzi też pod ASan/UBSan;
  offscreen stres-test nawigacji (każdy wiersz listy, przełączanie widoku 20×, zmiana czcionki i
  palety, zmniejszanie okna na każdej stronie) bez błędów sanitizerów.

### 0.18.2 — strona Play nie jest ucinana, spójne rozmiary, paski ze skalą

- Etykiety stanu („● Uruchomiona”), faktów i uwagi przy „Zapisz w Steam” zgłaszały ~585 px
  minimum (zawijany rich text), więc strona Play była szersza niż panel boczny i ucinana po
  prawej — razem z napisem „Graj”, wyśrodkowanym poza widocznym obszarem. Zawijają się teraz do
  szerokości panelu; panel boczny ma minimum równe stronie Play (najdłuższy przełącznik opcji
  uruchamiania w danym języku) plus pasek przewijania. Okno nadal ≤ 972 px we wszystkich
  językach.
- Rozmiar na stronie Play to ta sama suma co na kafelku (gra, prefiks, cache shaderów,
  warsztat), z plikami gry w nawiasie, gdy reszta coś dokłada — wcześniej kafelek pokazywał
  163,2 GiB, a Play 162,1 GiB (same pliki gry).
- Plakietka platformy (Linux/Proton) przeniesiona z okładki pod nią, przed rozmiar: na okładce
  zasłaniała logo gry. Plakietki stanu (brak Protona, resztki, niezainstalowana) zostają na okładce.
- Telemetria → Gry: przy sortowaniu „Ostatnio grane” pasek liczony był z dni od ostatniej gry
  (730 − dni), więc gry z ostatnich tygodni miały paski tej samej długości. Teraz kolejność jest
  wg daty, a pasek to czas gry, podpisany („12/5/26 · grano 773 h”). Do tego każdy wiersz liczył
  pełną długość od szerokości własnego podpisu — skala jest teraz wspólna (najszerszy podpis).
- Paczki dla Fedory 43/44 (też Nobara, Bazzite przez rpm-ostree) i Ubuntu 24.04/26.04 (Mint 22/23):
  CPack w CMakeLists.txt, `packaging/linux/build-in-container.sh` buduje w kontenerze podman,
  odpala testy i instaluje wynik w świeżym kontenerze (`cairn --report`). Warstwa 32-bitowa idzie
  do katalogu 32-bitowych bibliotek danej dystrybucji (`CAIRN_LIB32_DIR`: lib32 / lib /
  lib/i386-linux-gnu), bo manifest podaje bibliotekę po nazwie. Wymagane Qt obniżone z 6.10 do 6.4:
  przeszkadzały tylko forma `qt_add_lrelease` bez celu (6.7+), `NonPathWildcardConversion` (6.6+;
  dopasowujemy pojedyncze nazwy, więc domyślna konwersja działa tak samo) i
  `beginFilterChange` (6.10; starsze dostają `invalidateFilter`). Test sprzątania pomija część
  z folderem tylko do odczytu, gdy działa jako root (kontener budujący).
- README: sekcje zamiast ściany tekstu, zrzuty (motyw Ember), sieć tylko na żądanie, wsparcie.

### 0.19.0 — miejsce na punkty przywracania

- Przed utworzeniem punktu przywracania i przed przywróceniem CAIRN liczy, ile zajmie kopia na
  docelowym dysku: nic, gdy źródło i cel leżą na jednym systemie plików z reflinkami (btrfs, XFS,
  bcachefs, ZFS), rozmiar plików w przeciwnym razie (ext4 — domyślny na Mincie i Ubuntu — to
  pełna kopia). Przy braku miejsca (z zapasem 256 MiB) odmawia, zanim cokolwiek zapisze.
  Przywrócenie sprawdza obie kopie naraz (bieżący prefix do punktu „przed przywróceniem” i punkt
  obok prefixu); na jednym dysku sumują się.
- Automatyczne punkty „przed przywróceniem” można ograniczyć: „Automatyczne punkty przywracania
  trzymane na grę” na stronie punktów przywracania (domyślnie wszystkie, jak kopie zapisów).
  Nadmiar — najstarsze — znika po kolejnym przywróceniu tej gry, z wpisem w historii operacji.
  Punkty utworzone ręcznie nigdy nie są usuwane.
  Zostają też punkt właśnie przywrócony i świeży punkt bezpieczeństwa, nawet gdy zegar się cofnął
  i wyglądają na najstarsze. Potwierdzenie przywrócenia mówi z góry, ile punktów zniknie.
- Nazwa systemu plików nie przesądza o reflinku (btrfs z `chattr +C`, XFS bez reflink, ZFS bez
  klonowania bloków kopiują w całości), więc przed uznaniem kopii za darmową CAIRN klonuje na próbę
  jeden plik do bezimiennego pliku tymczasowego.

### 0.19.1 — metainfo i budowanie paczek na GitHubie

- `packaging/io.github.re_v0.Cairn.metainfo.xml` (AppStream): opis, zrzuty i historia wydań
  dla sklepów z aplikacjami (GNOME Software, Discover, Menedżer oprogramowania). Sprawdza je test
  `metainfo`, gdy w systemie jest `appstreamcli`.
- `.github/workflows/build.yml`: push do main i pull requesty budują pięć paczek tym samym
  `packaging/linux/build-in-container.sh` co lokalnie (doszedł `arch latest`).
- `.github/workflows/release.yml`: tag `v*` buduje paczki i zakłada **szkic** wydania; opis bierze
  z metainfo (`packaging/release-notes.py`, odmawia, gdy wersje w plikach się nie zgadzają).
  Opublikowanego wydania nie nadpisuje.
- `packaging/publish-release.sh vX.Y.Z` pobiera szkic, sprawdza sumy, podpisuje kluczem z tego
  komputera i po potwierdzeniu publikuje. Klucz nie trafia na GitHuba.

Nowe wydanie: wersja w CMakeLists.txt i PKGBUILD, wpis `<release>` na górze metainfo, commit,
podpisany tag, push, a gdy szkic jest gotowy — `publish-release.sh`.

### 0.20.0 — gamescope w opcjach uruchamiania

- Przełącznik „Gamescope”: `gamescope -W -H -r --force-grab-cursor [--adaptive-sync] -f -- %command%`,
  za zmiennymi, przed innymi nakładkami (gamemoderun działa na grę). Pod nim: ekran, rozdzielczość
  gry, trzymanie kursora (domyślnie włączone), VRR. Opcje gamescope wpisane ręcznie, których CAIRN
  nie zna, zostają.
- Ekran z jądra (`displays.cpp`: sysfs i ioctl DRM): prawdziwe piksele i odświeżanie niezależnie
  od skalowania pulpitu, VRR z `vrr_capable`. Pytana jest tylko karta, która steruje włączonym
  ekranem, więc uśpiony dGPU się nie budzi. Bez dostępu do karty: tryb z sysfs i to, co mówi Qt.
- Przy dwóch kartach `--prefer-vk-device` wskazuje kartę ekranu; gra wybiera swoją sama.
- Mniejsza rozdzielczość gry: stopnie FSR (77/67/59/50 %), `-F fsr`. Na NVIDII bez filtra: FSR, NIS
  i SGSR wywracają tam gamescope 3.17.3 (sterownik 620.85), zwykłe skalowanie działa. Na NVIDII
  gamescope pada też przy zamykaniu, już po wyjściu z gry.
- Natywny Wayland i gamescope wykluczają się (gra ominęłaby gamescope). HDR w gamescope to
  `--hdr-enabled`; po wyłączeniu gamescope HDR wraca na natywny Wayland.
- Warstwa klatek pomija sam gamescope (na X11 nagrywałby się obok gry).
- Filtry gamescope (FSR, NIS, SGSR, ostre piksele) do wyboru przy mniejszej rozdzielczości gry;
  na NVIDII tylko gładkie, bo pozostałe (także `nearest`) wywracają gamescope.

Skalowanie w Protonie: `PROTON_DLSS_UPGRADE`, `PROTON_FSR4_UPGRADE`, `PROTON_XESS_UPGRADE`,
`PROTON_USE_OPTISCALER` i napisy `PROTON_*_INDICATOR`. Znają je GE-Proton i proton-cachyos, Proton
Valve nie, więc CAIRN czyta skrypt `proton` wybranego dla gry narzędzia i wyszarza to, czego w nim
nie ma. DLSS wymaga karty NVIDIA, FSR 4 AMD. Pliki pobiera Proton przy starcie gry; ostrzeżenie
o anti-cheacie jest w podpowiedzi.

Gry linuksowe (tylko dla nich widoczne):
- `cairn-system-libs %command%` (skrypt w /usr/bin): wycina z polecenia Steama kontener
  (`SteamLinuxRuntime*/_v2-entry-point … --`, także scout w soldierze) i ścieżki runtime'u
  z `LD_LIBRARY_PATH`. Gry na Protonie i nieznane postacie polecenia puszcza bez zmian.
  `STEAM_RUNTIME=0` w opcjach gry kontenera nie wyłącza. Po włączeniu CAIRN pyta `ldd`, czego
  brakuje w systemie i w folderze gry, i pisze to pod przełącznikiem.
- `SDL_DYNAMIC_API` z SDL2 systemu (włącza też biblioteki systemu: w kontenerze tej ścieżki nie ma),
  `SDL_VIDEODRIVER=wayland,x11` (wyklucza się z gamescope), `mesa_glthread` i
  `__GL_THREADED_OPTIMIZATIONS`, `LC_NUMERIC=C`.

### 0.20.1 — zapis po zamknięciu Steama, Steam w piaskownicy

- Przy włączonym Steamie przycisk zmienia się w „Zapisz po zamknięciu Steama”. Zmiana czeka
  w `~/.local/share/cairn/launch-options-waiting.json` (gra, konto, opcje przed i po) i zapisuje
  się, gdy procesu Steama nie ma, a plik konta od 2 s się nie zmienia. Robi to okno (co 3 s, dopóki
  coś czeka, także z ukrytym panelem) albo `cairn-watch` (co minutę); listę chroni blokada pliku.
  „Nie zapisuj” wycofuje. Zmiana przetrwa zamknięcie CAIRN.
- Gdy opcje w pliku są inne niż przy wyborze, zostają te ze Steama, a CAIRN mówi o tym oknem lub
  powiadomieniem. To, co jest właśnie wpisywane w polu, nie ginie.
- Klient Steama z grudnia 2026 zastąpił `appcache/appinfo.vdf` 256 plikami
  `appcache/appinfo/appinfo_00…ff.vdf` (magic 0x0756442a; układ opisany w `appinfo.cpp`: nagłówek 44 B,
  wpisy 80 B plus 4 B razy licznik z pozycji 62, nazwy kluczy, dane jak w v29). CAIRN czyta oba,
  a gdy są oba, nowsze. Uszkodzony plik gubi tylko swoje gry.
- „Proton missing” nie dotyczy runtime'ów linuksowych (`steamlinuxruntime*`, `legacysteamruntime`)
  ani sytuacji, gdy nie udało się odczytać listy narzędzi Steama. Brak pamięci podręcznej Steama
  jest teraz zgłaszany w Problemach, a nie przemilczany. Bez niej platformę podpowiada
  narzędzie ustawione dla gry.
- Steam z Flatpaka/Snapa: gamemoderun i gamescope szukane są w plikach tamtego Steama (aplikacja,
  rozszerzenia VulkanLayer i Utility, runtime), nie w systemie. Biblioteki systemu, SDL systemu
  i rejestrator klatek są tam niedostępne: piaskownica nie widzi systemu.

## Poza zakresem

- **Menedżer modów** (load order, `plugins.txt`, LOOT, BSA/BA2, FOMOD, SKSE/F4SE/NVSE,
  REDmod/CET). Osobny projekt, który może używać backendu wariantów CAIRN.
  Istniejące narzędzia do porównania: Limo (C++/Qt), MO2 pod Protonem,
  Nexus Mods App, Jackify (instalator modlist Wabbajacka na Linuksie).
- Instalowanie i pobieranie gier, zamiennik klienta Steama.
- Automatyczne kasowanie cache lub prefixów.
- Gwarancja, że dana wersja Protona działa.
- Backup plików gry w restore prefixu.

## Ryzyka techniczne

- Biblioteki na różnych dyskach, bind mountach, autofs, symlinkach.
- Rozmiar przy CoW/reflinkach nie jest jedną dokładną liczbą.
- Restore nie może kolidować z działającą grą ani Steamem.
- Proton aktualizuje prefix przy zmianie wersji.
- Steam przy „verify” i aktualizacji może nadpisać lub usunąć zawartość katalogu gry.

## Kształt implementacji

- C++20, Qt 6 (Widgets), CMake.
- `slc_core` (tylko QtCore): parser VDF tekstowy i binarny, lokalizacja Steama,
  skaner bibliotek, mounty, rozmiary. Bez zależności od GUI — testy i CLI na nim.
- `cairn`: GUI + CLI.
- SQLite od 0.2 (rejestr operacji); 0.1 nie trzyma stanu.

## Kryterium sukcesu

Użytkownik z kilkoma bibliotekami na różnych dyskach szybko odpowiada: co Steam
trzyma gdzie, ile to zajmuje, co jest pozostałością, który prefix da się przywrócić
— bez ręcznego przeklikiwania katalogów i bez ryzyka cichych zmian.
