#ifndef NP_LANG_H
#define NP_LANG_H

/* 0 = Console language (auto-detected), 1..15 = explicit languages */
#define NP_LANG_CHOICE_COUNT 16
#define NP_LANG_STR_COUNT    15

typedef enum {
    NP_LANG_AUTO = 0,
    NP_LANG_EN   = 1,
    NP_LANG_DE   = 2,
    NP_LANG_ES   = 3,
    NP_LANG_FR   = 4,
    NP_LANG_IT   = 5,
    NP_LANG_NL   = 6,
    NP_LANG_PL   = 7,
    NP_LANG_PTBR = 8,
    NP_LANG_PTPT = 9,
    NP_LANG_RU   = 10,
    NP_LANG_TR   = 11,
    NP_LANG_AR   = 12,
    NP_LANG_FA   = 13,
    NP_LANG_ID   = 14,
    NP_LANG_UR   = 15
} NpLangId;

typedef struct {
    const char *name;
    const char *code;
    const char *tab_discover;
    const char *tab_browse;
    const char *tab_downloads;
    const char *tab_settings;
    const char *cat_all;
    const char *cat_action;
    const char *cat_adventure;
    const char *cat_racing;
    const char *cat_sports;
    const char *cat_installed;
    const char *installed_badge;
    const char *no_games_cat;
    const char *btn_install;
    const char *btn_download;
    const char *btn_back;
    const char *btn_close;
    const char *btn_switch_tab;
    const char *btn_settings;
    const char *btn_category;
    const char *btn_change_apply;
    const char *dl_title;
    const char *dl_storage;
    const char *dl_internal_lbl;
    const char *dl_usb_lbl;
    const char *dl_free;
    const char *dl_used_of;
    const char *dl_not_connected;
    const char *dl_local_pkgs;
    const char *dl_internal;
    const char *dl_usb;
    const char *dl_no_local;
    const char *dl_no_local_sub;
    const char *dl_press_install;
    const char *dl_btn_install_pkg;
    const char *dl_btn_delete_pkg;
    const char *dl_btn_refresh;
    const char *dl_btn_pause;
    const char *dl_btn_resume;
    const char *dl_btn_cancel;
    const char *dl_btn_dismiss;
    const char *dl_paused_badge;
    const char *set_title;
    const char *set_console_lang;
    const char *set_music;
    const char *set_language;
    const char *set_pkg_downloads;
    const char *set_disk;
    const char *set_delete_after;
    const char *set_support;
    const char *val_on;
    const char *val_off;
    const char *val_ask;
    const char *val_direct_queue;
    const char *val_save_disk;
    const char *set_music_desc;
    const char *set_lang_desc;
    const char *set_pkg_desc;
    const char *set_pkg_opt0;
    const char *set_pkg_opt1;
    const char *set_pkg_opt2;
    const char *set_disk_desc;
    const char *set_del_desc;
    const char *set_del_opt0;
    const char *set_del_opt1;
    const char *set_support_desc;
    const char *set_support_title;
    const char *set_support_kofi;
    const char *set_support_x;
    const char *set_support_github;
    const char *set_support_scan;
    const char *toast_dl_bg;
    const char *toast_dl_busy;
    const char *toast_dl_paused;
    const char *toast_dl_resumed;
    const char *toast_dl_cancelling;
    const char *toast_refreshed;
    const char *toast_deleted_pkg;
} NpStrings;

static const NpStrings k_lang_table[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    {
        "English", "EN",
        "Discover", "Browse", "Downloads", "Settings",
        "All", "Action", "Adventure", "Racing", "Sports", "Installed",
        "INSTALLED", "No games in this category yet.",
        "Install", "Download", "Back", "Close", "Switch Tab", "Settings", "Category", "Change / Apply",
        "Downloads", "STORAGE", "Internal storage", "USB drive 0", "free", "used", "Not connected",
        "Local Packages", "Internal (/data/pkg)", "USB Drive 0 (/mnt/usb0)",
        "No downloads or local .pkg files", "Select any game in Discover or Browse to install or download.",
        "Press X to Install", "Install PKG", "Delete PKG", "Refresh", "Pause", "Resume", "Cancel", "Dismiss", "PAUSED",
        "Settings", "Console language", "Music", "Language", "PKG Downloads", "Disk for Downloads", "Delete PKGs after installing", "Support & Accounts",
        "On", "Off", "Ask", "Direct PS5", "Save to Disk",
        "Enable or disable background music inside NextPort Store.",
        "Choose Console language (auto) or pick your preferred language.",
        "Choose what happens when you press X on a game.",
        "Ask every time (Install / Download)", "Direct PS5 (Install)", "Save PKG to Disk (Download)",
        "Select where local .pkg downloads are saved.",
        "Automatically remove local .pkg files after installation.",
        "On (Recommended - saves PS5 storage)", "Off (Keep .pkg files after install)",
        "Scan a QR code or use the links below to support & follow NextPort:",
        "Support NextPort", "Support on Ko-fi", "Follow on X", "GitHub & Releases", "Scan QR",
        "Downloading in background!", "A download is already running", "Download paused", "Download resumed",
        "Cancelling download...", "Storage & PKG list refreshed", "Deleted local PKG file"
    },
    /* 1 -> DE */
    {
        "Deutsch", "DE",
        "Entdecken", "Stöbern", "Downloads", "Optionen",
        "Alle", "Action", "Abenteuer", "Rennen", "Sport", "Installiert",
        "INSTALLIERT", "Noch keine Spiele in dieser Kategorie.",
        "Installieren", "Herunterladen", "Zurück", "Schließen", "Tab wechseln", "Optionen", "Kategorie", "Ändern",
        "Downloads", "SPEICHER", "Interner Speicher", "USB-Laufwerk 0", "frei", "belegt", "Nicht verbunden",
        "Lokale Pakete", "Intern (/data/pkg)", "USB-Laufwerk 0 (/mnt/usb0)",
        "Keine Downloads oder lokale .pkg-Dateien", "Wähle ein Spiel unter Entdecken oder Stöbern aus.",
        "X zum Installieren", "PKG install.", "Löschen", "Aktualisieren", "Pause", "Fortsetzen", "Abbrechen", "Schließen", "PAUSIERT",
        "Einstellungen", "Konsolensprache", "Musik", "Sprache", "PKG-Downloads", "Speicherort", "PKG nach Install. löschen", "Support & Konten",
        "Ein", "Aus", "Fragen", "Direkte PS5-Warteschlange", "Auf Speicher sichern",
        "Hintergrundmusik in NextPort Store ein- oder ausschalten.",
        "Wähle Konsolensprache (automatisch) oder deine bevorzugte Sprache.",
        "Wähle, was beim Drücken von X auf ein Spiel passiert.",
        "Jedes Mal fragen (Installieren / Laden)", "Direkte PS5-Warteschlange (Sofort)", "PKG auf Speicher sichern",
        "Wähle den Speicherort für heruntergeladene .pkg-Dateien.",
        "Lokale .pkg-Dateien nach Installation automatisch löschen.",
        "Ein (Empfohlen - spart Speicherplatz)", "Aus (.pkg-Dateien behalten)",
        "Scanne einen QR-Code oder nutze die Links zum Unterstützen & Folgen:",
        "NextPort unterstützen", "Unterstützen auf Ko-fi", "Folgen auf X", "GitHub & Releases", "QR scannen",
        "Download läuft im Hintergrund!", "Ein Download läuft bereits", "Download pausiert", "Download fortgesetzt",
        "Download wird abgebrochen...", "Speicherliste aktualisiert", "PKG-Datei gelöscht"
    },
    /* 2 -> ES */
    {
        "Español", "ES",
        "Descubrir", "Explorar", "Descargas", "Ajustes",
        "Todos", "Acción", "Aventura", "Carreras", "Deportes", "Instalados",
        "INSTALADO", "No hay juegos en esta categoría.",
        "Instalar", "Descargar", "Volver", "Cerrar", "Pestaña", "Ajustes", "Categoría", "Cambiar",
        "Descargas", "ALMACENAMIENTO", "Almacenamiento interno", "Unidad USB 0", "libres", "usados", "Desconectado",
        "Paquetes locales", "Interno (/data/pkg)", "Unidad USB 0 (/mnt/usb0)",
        "Sin descargas ni archivos .pkg locales", "Selecciona un juego en Descubrir o Explorar para instalar.",
        "Pulsa X para instalar", "Instalar PKG", "Eliminar", "Actualizar", "Pausar", "Reanudar", "Cancelar", "Cerrar", "PAUSADO",
        "Ajustes", "Idioma de la consola", "Música", "Idioma", "Descargas PKG", "Disco de descargas", "Borrar PKG al instalar", "Soporte y Cuentas",
        "Activado", "Desactivado", "Preguntar", "Cola directa PS5", "Guardar en disco",
        "Activa o desactiva la música de fondo en NextPort Store.",
        "Elige el idioma de la consola (auto) o tu idioma preferido.",
        "Elige qué ocurre al pulsar X en un juego.",
        "Preguntar siempre (Instalar / Descargar)", "Cola directa PS5 (Instantáneo)", "Guardar PKG en disco",
        "Selecciona dónde guardar los archivos .pkg descargados.",
        "Elimina automáticamente el archivo .pkg tras instalar.",
        "Activado (Recomendado - ahorra espacio)", "Desactivado (Conservar .pkg)",
        "Escanea un código QR o usa los enlaces para seguir y apoyar:",
        "Apoyar NextPort", "Apoyar en Ko-fi", "Seguir en X", "GitHub y Versiones", "Escanear QR",
        "¡Descargando en segundo plano!", "Ya hay una descarga en curso", "Descarga pausada", "Descarga reanudada",
        "Cancelando descarga...", "Lista de almacenamiento actualizada", "Archivo PKG eliminado"
    },
    /* 3 -> FR */
    {
        "Français", "FR",
        "Découvrir", "Explorer", "Télécharg.", "Paramètres",
        "Tous", "Action", "Aventure", "Course", "Sport", "Installés",
        "INSTALLÉ", "Aucun jeu dans cette catégorie.",
        "Installer", "Télécharger", "Retour", "Fermer", "Onglets", "Paramètres", "Catégorie", "Modifier",
        "Téléchargements", "STOCKAGE", "Stockage interne", "Clé USB 0", "libres", "utilisés", "Non connecté",
        "Paquets locaux", "Interne (/data/pkg)", "Clé USB 0 (/mnt/usb0)",
        "Aucun téléchargement ni fichier .pkg local", "Sélectionnez un jeu dans Découvrir ou Explorer pour l'installer.",
        "X pour installer", "Installer PKG", "Supprimer", "Actualiser", "Pause", "Reprendre", "Annuler", "Fermer", "EN PAUSE",
        "Paramètres", "Langue de la console", "Musique", "Langue", "Téléchargements PKG", "Disque de stockage", "Supprimer PKG après install.", "Soutien & Comptes",
        "Activé", "Désactivé", "Demander", "Direct PS5", "Enregistrer sur disque",
        "Activer ou désactiver la musique dans NextPort Store.",
        "Choisissez la langue de la console (auto) ou votre langue.",
        "Choisissez l'action lorsque vous appuyez sur X sur un jeu.",
        "Demander à chaque fois (Installer / Télécharger)", "Direct PS5 (Installer)", "Enregistrer le PKG sur disque (Télécharger)",
        "Choisissez où enregistrer les fichiers .pkg téléchargés.",
        "Supprimer automatiquement le fichier .pkg après l'installation.",
        "Activé (Recommandé - libère l'espace)", "Désactivé (Conserver les .pkg)",
        "Scannez un QR code ou utilisez les liens pour suivre et soutenir :",
        "Soutenir NextPort", "Soutenir sur Ko-fi", "Suivre sur X", "GitHub & Mises à jour", "Scanner QR",
        "Téléchargement en arrière-plan !", "Un téléchargement est déjà en cours", "Téléchargement en pause", "Téléchargement repris",
        "Annulation du téléchargement...", "Liste actualisée", "Fichier PKG supprimé"
    },
    /* 4 -> IT */
    {
        "Italiano", "IT",
        "Scopri", "Esplora", "Download", "Impostazioni",
        "Tutti", "Azione", "Avventura", "Corse", "Sport", "Installati",
        "INSTALLATO", "Nessun gioco in questa categoria.",
        "Installa", "Scarica", "Indietro", "Chiudi", "Cambia scheda", "Impostazioni", "Categoria", "Modifica",
        "Download", "ARCHIVIAZIONE", "Archiviazione interna", "Unità USB 0", "liberi", "usati", "Non connesso",
        "Pacchetti locali", "Interno (/data/pkg)", "Unità USB 0 (/mnt/usb0)",
        "Nessun download o file .pkg locale", "Seleziona un gioco in Scopri o Esplora per installarlo.",
        "Premi X per installare", "Installa PKG", "Elimina", "Aggiorna", "Pausa", "Riprendi", "Annulla", "Chiudi", "IN PAUSA",
        "Impostazioni", "Lingua console", "Musica", "Lingua", "Download PKG", "Disco di salvataggio", "Elimina PKG dopo install.", "Supporto e Account",
        "Attivo", "Disattivo", "Chiedi", "Coda diretta PS5", "Salva su disco",
        "Attiva o disattiva la musica di sottofondo in NextPort Store.",
        "Scegli la lingua della console (auto) o la tua lingua preferita.",
        "Scegli cosa succede quando premi X su un gioco.",
        "Chiedi ogni volta (Installa / Scarica)", "Coda diretta PS5 (Istantaneo)", "Salva PKG su disco",
        "Scegli dove salvare i file .pkg scaricati.",
        "Rimuovi automaticamente i file .pkg dopo l'installazione.",
        "Attivo (Consigliato - risparmia spazio)", "Disattivo (Mantieni i file .pkg)",
        "Scansiona un QR code o usa i link per seguire e supportare:",
        "Supporta NextPort", "Supporta su Ko-fi", "Segui su X", "GitHub e Rilasci", "Scansiona QR",
        "Download in background avviato!", "Un download è già in corso", "Download in pausa", "Download ripreso",
        "Annullamento download...", "Elenco archiviazione aggiornato", "File PKG eliminato"
    },
    /* 5 -> NL */
    {
        "Nederlands", "NL",
        "Ontdekken", "Bladeren", "Downloads", "Instellingen",
        "Alle", "Actie", "Avontuur", "Racen", "Sport", "Geïnstalleerd",
        "GEÏNSTALLEERD", "Nog geen games in deze categorie.",
        "Installeren", "Downloaden", "Terug", "Sluiten", "Tabblad", "Instellingen", "Categorie", "Wijzigen",
        "Downloads", "OPSLAG", "Interne opslag", "USB-station 0", "vrij", "gebruikt", "Niet verbonden",
        "Lokale pakketten", "Intern (/data/pkg)", "USB-station 0 (/mnt/usb0)",
        "Geen downloads of lokale .pkg-bestanden", "Kies een game in Ontdekken of Bladeren om te installeren.",
        "Druk op X om te installeren", "Installeer PKG", "Verwijderen", "Vernieuwen", "Pauzeren", "Hervatten", "Annuleren", "Sluiten", "GEPAUZEERD",
        "Instellingen", "Consoletaal", "Muziek", "Taal", "PKG-downloads", "Opslagschijf", "PKG verwijderen na install.", "Steun & Accounts",
        "Aan", "Uit", "Vragen", "Directe PS5-wachtrij", "Opslaan op schijf",
        "Achtergrondmuziek in NextPort Store in- of uitschakelen.",
        "Kies Consoletaal (automatisch) of je gewenste taal.",
        "Kies wat er gebeurt wanneer je op X drukt bij een game.",
        "Elke keer vragen (Installeren / Downloaden)", "Directe PS5-wachtrij (Direct)", "PKG opslaan op schijf",
        "Kies waar gedownloade .pkg-bestanden worden opgeslagen.",
        "Verwijder lokale .pkg-bestanden automatisch na installatie.",
        "Aan (Aanbevolen - bespaart ruimte)", "Uit (.pkg-bestanden bewaren)",
        "Scan een QR-code of gebruik de links om NextPort te steunen:",
        "Steun NextPort", "Steun op Ko-fi", "Volg op X", "GitHub & Releases", "Scan QR",
        "Downloaden op achtergrond!", "Er loopt al een download", "Download gepauzeerd", "Download hervat",
        "Download annuleren...", "Opslaglijst vernieuwd", "PKG-bestand verwijderd"
    },
    /* 6 -> PL */
    {
        "Polski", "PL",
        "Odkrywaj", "Przeglądaj", "Pobieranie", "Ustawienia",
        "Wszystkie", "Akcja", "Przygoda", "Wyścigi", "Sport", "Zainstalowane",
        "ZAINSTALOWANO", "Brak gier w tej kategorii.",
        "Zainstaluj", "Pobierz", "Wstecz", "Zamknij", "Zakładka", "Ustawienia", "Kategoria", "Zmień",
        "Pobieranie", "PAMIĘĆ", "Pamięć wewnętrzna", "Dysk USB 0", "wolne", "zajęte", "Niepodłączony",
        "Lokalne pakiety", "Wewnętrzna (/data/pkg)", "Dysk USB 0 (/mnt/usb0)",
        "Brak pobrań lub lokalnych plików .pkg", "Wybierz grę w Odkrywaj lub Przeglądaj, aby zainstalować.",
        "Naciśnij X, aby zainstalować", "Zainstaluj PKG", "Usuń PKG", "Odśwież", "Pauza", "Wznów", "Anuluj", "Zamknij", "WSTRZYMANO",
        "Ustawienia", "Język konsoli", "Muzyka", "Język", "Pobieranie PKG", "Dysk docelowy", "Usuń PKG po instalacji", "Wsparcie i Konta",
        "Wł.", "Wył.", "Pytaj", "Bezpośrednia kolejka PS5", "Zapisz na dysku",
        "Włącz lub wyłącz muzykę w tle w NextPort Store.",
        "Wybierz język konsoli (auto) lub preferowany język.",
        "Wybierz, co się stanie po naciśnięciu X na grze.",
        "Pytaj za każdym razem (Zainstaluj / Pobierz)", "Bezpośrednia kolejka PS5", "Zapisz PKG na dysku",
        "Wybierz miejsce zapisywania pobranych plików .pkg.",
        "Automatycznie usuwaj pliki .pkg po instalacji.",
        "Wł. (Zalecane - oszczędza miejsce)", "Wył. (Zachowaj pliki .pkg)",
        "Zeskanuj kod QR lub użyj linków, aby wesprzeć NextPort:",
        "Wesprzyj NextPort", "Wesprzyj na Ko-fi", "Obserwuj na X", "GitHub i Wydania", "Skanuj QR",
        "Pobieranie w tle!", "Pobieranie już trwa", "Pobieranie wstrzymane", "Pobieranie wznowione",
        "Anulowanie pobierania...", "Odświeżono listę pamięci", "Usunięto plik PKG"
    },
    /* 7 -> PT-BR */
    {
        "Português (Brasil)", "PT-BR",
        "Descobrir", "Explorar", "Downloads", "Ajustes",
        "Todos", "Ação", "Aventura", "Corrida", "Esportes", "Instalados",
        "INSTALADO", "Nenhum jogo nesta categoria.",
        "Instalar", "Baixar", "Voltar", "Fechar", "Trocar aba", "Ajustes", "Categoria", "Alterar",
        "Downloads", "ARMAZENAMENTO", "Armazenamento interno", "Unidade USB 0", "livres", "usados", "Desconectado",
        "Pacotes locais", "Interno (/data/pkg)", "Unidade USB 0 (/mnt/usb0)",
        "Nenhum download ou arquivo .pkg local", "Selecione um jogo em Descobrir ou Explorar para instalar.",
        "Pressione X para instalar", "Instalar PKG", "Excluir", "Atualizar", "Pausar", "Retomar", "Cancelar", "Fechar", "PAUSADO",
        "Ajustes", "Idioma do console", "Música", "Idioma", "Downloads PKG", "Disco de download", "Excluir PKG após instalar", "Suporte e Contas",
        "Ligado", "Desligado", "Perguntar", "Fila direta PS5", "Salvar no disco",
        "Ative ou desative a música de fundo no NextPort Store.",
        "Escolha o idioma do console (auto) ou seu idioma preferido.",
        "Escolha o que acontece ao pressionar X em um jogo.",
        "Perguntar sempre (Instalar / Baixar)", "Fila direta PS5 (Instantâneo)", "Salvar PKG no disco",
        "Escolha onde salvar os arquivos .pkg baixados.",
        "Remove automaticamente o arquivo .pkg após a instalação.",
        "Ligado (Recomendado - economiza espaço)", "Desligado (Manter arquivos .pkg)",
        "Escaneie um QR Code ou use os links abaixo para apoiar:",
        "Apoiar NextPort", "Apoiar no Ko-fi", "Seguir no X", "GitHub e Versões", "Escanear QR",
        "Baixando em segundo plano!", "Um download já está em andamento", "Download pausado", "Download retomado",
        "Cancelando download...", "Armazenamento atualizado", "Arquivo PKG excluído"
    },
    /* 8 -> PT-PT */
    {
        "Português (Portugal)", "PT-PT",
        "Descobrir", "Explorar", "Transfer.", "Definições",
        "Todos", "Ação", "Aventura", "Corridas", "Desporto", "Instalados",
        "INSTALADO", "Nenhum jogo nesta categoria.",
        "Instalar", "Transferir", "Voltar", "Fechar", "Mudar aba", "Definições", "Categoria", "Alterar",
        "Transferências", "ARMAZENAMENTO", "Armazenamento interno", "Unidade USB 0", "livres", "usados", "Desligado",
        "Pacotes locais", "Interno (/data/pkg)", "Unidade USB 0 (/mnt/usb0)",
        "Sem transferências ou ficheiros .pkg locais", "Selecione um jogo em Descobrir ou Explorar para instalar.",
        "Prima X para instalar", "Instalar PKG", "Eliminar", "Atualizar", "Pausar", "Retomar", "Cancelar", "Fechar", "EM PAUSA",
        "Definições", "Idioma da consola", "Música", "Idioma", "Transferências PKG", "Disco de destino", "Eliminar PKG após instalar", "Apoio e Contas",
        "Ligado", "Desligado", "Perguntar", "Fila direta PS5", "Guardar no disco",
        "Ative ou desative a música de fundo na NextPort Store.",
        "Escolha o idioma da consola (auto) ou o seu idioma preferido.",
        "Escolha o que acontece ao premir X num jogo.",
        "Perguntar sempre (Instalar / Transferir)", "Fila direta PS5 (Instantâneo)", "Guardar PKG no disco",
        "Escolha onde guardar os ficheiros .pkg transferidos.",
        "Remove automaticamente o ficheiro .pkg após a instalação.",
        "Ligado (Recomendado - poupa espaço)", "Desligado (Manter ficheiros .pkg)",
        "Leia um código QR ou utilize as ligações para apoiar:",
        "Apoiar NextPort", "Apoiar no Ko-fi", "Seguir no X", "GitHub e Versões", "Ler QR",
        "A transferir em segundo plano!", "Já existe uma transferência ativa", "Transferência em pausa", "Transferência retomada",
        "A cancelar transferência...", "Lista atualizada", "Ficheiro PKG eliminado"
    },
    /* 9 -> RU */
    {
        "Русский", "RU",
        "Обзор", "Каталог", "Загрузки", "Настройки",
        "Все", "Экшен", "Приключения", "Гонки", "Спорт", "Установлено",
        "УСТАНОВЛЕНО", "В этой категории пока нет игр.",
        "Установить", "Скачать", "Назад", "Закрыть", "Вкладки", "Настройки", "Категория", "Изменить",
        "Загрузки", "ХРАНИЛИЩЕ", "Внутренняя память", "USB-диск 0", "свободно", "занято", "Не подключён",
        "Локальные пакеты", "Внутренняя (/data/pkg)", "USB-диск 0 (/mnt/usb0)",
        "Нет загрузок и локальных .pkg файлов", "Выберите игру в Обзоре или Каталоге для установки.",
        "Нажмите X для установки", "Установить PKG", "Удалить", "Обновить", "Пауза", "Продолжить", "Отмена", "Скрыть", "ПАУЗА",
        "Настройки", "Язык консоли", "Музыка", "Язык", "Загрузки PKG", "Диск для загрузок", "Удалять PKG после установки", "Поддержка и Аккаунты",
        "Вкл", "Выкл", "Спрашивать", "Очередь PS5", "Сохранить на диск",
        "Включить или выключить фоновую музыку в NextPort Store.",
        "Выберите язык консоли (авто) или нужный язык интерфейса.",
        "Выберите действие при нажатии X на игре.",
        "Спрашивать каждый раз (Установить / Скачать)", "Очередь PS5 (Мгновенная установка)", "Сохранить PKG на диск",
        "Выберите диск для сохранения загруженных файлов .pkg.",
        "Автоматически удалять .pkg после успешной установки.",
        "Вкл (Рекомендуется - экономит место)", "Выкл (Сохранять .pkg файлы)",
        "Отсканируйте QR-код или используйте ссылки ниже для поддержки:",
        "Поддержать NextPort", "Поддержать на Ko-fi", "Подписаться в X", "GitHub и Релизы", "Сканировать QR",
        "Загрузка в фоне!", "Загрузка уже выполняется", "Загрузка на паузе", "Загрузка продолжена",
        "Отмена загрузки...", "Список хранилища обновлён", "Локальный PKG удалён"
    },
    /* 10 -> TR */
    {
        "Türkçe", "TR",
        "Keşfet", "Göz At", "İndirmeler", "Ayarlar",
        "Tümü", "Aksiyon", "Macera", "Yarış", "Spor", "Yüklü",
        "YÜKLÜ", "Bu kategoride henüz oyun yok.",
        "Yükle", "İndir", "Geri", "Kapat", "Sekme Değiştir", "Ayarlar", "Kategori", "Değiştir",
        "İndirmeler", "DEPOLAMA", "Dahili depolama", "USB sürücü 0", "boş", "kullanılan", "Bağlı değil",
        "Yerel Paketler", "Dahili (/data/pkg)", "USB Sürücü 0 (/mnt/usb0)",
        "İndirme veya yerel .pkg dosyası yok", "Yüklemek için Keşfet veya Göz At bölümünden bir oyun seçin.",
        "Yüklemek için X'e basın", "PKG Yükle", "PKG Sil", "Yenile", "Duraklat", "Devam Et", "İptal", "Kapat", "DURAKLATILDI",
        "Ayarlar", "Konsol dili", "Müzik", "Dil", "PKG İndirmeleri", "İndirme Diski", "Yüklemeden sonra PKG sil", "Destek ve Hesaplar",
        "Açık", "Kapalı", "Sor", "Doğrudan PS5 Kuyruğu", "Diske Kaydet",
        "NextPort Store içindeki arka plan müziğini açın veya kapatın.",
        "Konsol dilini (otomatik) veya tercih ettiğiniz dili seçin.",
        "Bir oyunda X tuşuna bastığınızda ne olacağını seçin.",
        "Her seferinde sor (Yükle / İndir)", "Doğrudan PS5 Kuyruğu (Anında)", "PKG'yi Diske Kaydet",
        "İndirilen .pkg dosyalarının kaydedileceği yeri seçin.",
        "Kurulumdan sonra yerel .pkg dosyalarını otomatik sil.",
        "Açık (Önerilen - depolama alanı kazandırır)", "Kapalı (.pkg dosyalarını sakla)",
        "Projeyi desteklemek ve takip etmek için QR tarayın veya bağlantıları kullanın:",
        "NextPort'u Destekle", "Ko-fi'de Destekle", "X'te Takip Et", "GitHub ve Sürümler", "QR Tara",
        "Arka planda indiriliyor!", "Zaten bir indirme devam ediyor", "İndirme duraklatıldı", "İndirme devam ediyor",
        "İndirme iptal ediliyor...", "Depolama listesi yenilendi", "Yerel PKG dosyası silindi"
    },
    /* 11 -> AR */
    {
        "العربية", "AR",
        "اكتشف", "تصفح", "التحميلات", "الإعدادات",
        "الكل", "أكشن", "مغامرات", "سباقات", "رياضة", "المثبتة",
        "مثبتة", "لا توجد ألعاب في هذا التصنيف حالياً.",
        "تثبيت", "تحميل", "رجوع", "إغلاق", "تبديل القائمة", "الإعدادات", "التصنيف", "تغيير",
        "التحميلات", "التخزين", "التخزين الداخلي", "قرص USB 0", "متاحة", "مستخدمة", "غير متصل",
        "الملفات المحلية", "داخلي (/data/pkg)", "قرص USB 0 (/mnt/usb0)",
        "لا توجد تحميلات أو ملفات PKG محلية", "اختر أي لعبة من اكتشف أو تصفح للتثبيت أو التحميل.",
        "اضغط X للتثبيت", "تثبيت", "حذف", "تحديث", "إيقاف مؤقت", "استكمال", "إلغاء", "إخفاء", "متوقف مؤقتاً",
        "الإعدادات", "لغة النظام", "الموسيقى", "اللغة", "طريقة التحميل", "قرص التحميل", "حذف الملف بعد التثبيت", "الدعم والحسابات",
        "تشغيل", "إيقاف", "سؤال كل مرة", "مباشر PS5", "حفظ على القرص",
        "تشغيل أو إيقاف الموسيقى داخل متجر NextPort.",
        "اختر لغة النظام (تلقائي) أو اختر لغتك المفضلة.",
        "اختر ما يحدث عند الضغط على X على أي لعبة.",
        "سؤال كل مرة (تثبيت / تحميل)", "مباشر PS5 (تثبيت)", "حفظ ملف PKG على القرص (تحميل)",
        "اختر مكان حفظ ملفات PKG المحملة.",
        "حذف ملف PKG تلقائياً بعد اكتمال التثبيت لتوفير المساحة.",
        "تشغيل (موصى به - يوفر المساحة)", "إيقاف (الاحتفاظ بملف PKG)",
        "امسح رمز QR أو استخدم الروابط أدناه لدعم ومتابعة NextPort:",
        "ادعم NextPort", "الدعم عبر Ko-fi", "تابعنا على X", "GitHub والتحديثات", "امسح QR",
        "جاري التحميل في الخلفية!", "يوجد تحميل قيد التشغيل بالفعل", "تم إيقاف التحميل مؤقتاً", "تم استكمال التحميل",
        "جاري إلغاء التحميل...", "تم تحديث قائمة التخزين", "تم حذف ملف PKG بنجاح"
    },
    /* 12 -> FA */
    {
        "فارسی", "FA",
        "کشف", "مرور", "دانلودها", "تنظیمات",
        "همه", "اکشن", "ماجراجویی", "مسابقه‌ای", "ورزشی", "نصب‌شده",
        "نصب‌شده", "هنوز بازی در این دسته وجود ندارد.",
        "نصب", "دانلود", "بازگشت", "بستن", "تغییر تب", "تنظیمات", "دسته‌بندی", "تغییر",
        "دانلودها", "فضای ذخیره", "حافظه داخلی", "درایو USB 0", "آزاد", "استفاده شده", "متصل نیست",
        "فایل‌های محلی", "داخلی (/data/pkg)", "درایو USB 0 (/mnt/usb0)",
        "هیچ دانلود یا فایل PKG محلی وجود ندارد", "برای نصب یا دانلود یک بازی را از کشف یا مرور انتخاب کنید.",
        "X برای نصب", "نصب PKG", "حذف", "بروزرسانی", "توقف", "ادامه", "لغو", "بستن", "متوقف",
        "تنظیمات", "زبان کنسول", "موسیقی", "زبان", "دانلود PKG", "محل ذخیره", "حذف PKG پس از نصب", "حمایت و حساب‌ها",
        "روشن", "خاموش", "پرسیدن", "صف مستقیم PS5", "ذخیره در دیسک",
        "روشن یا خاموش کردن موسیقی پس‌زمینه در NextPort Store.",
        "زبان کنسول (خودکار) یا زبان دلخواه خود را انتخاب کنید.",
        "انتخاب کنید با زدن X روی بازی چه اتفاقی بیفتد.",
        "هر بار بپرس (نصب / دانلود)", "صف مستقیم PS5 (نصب فوری)", "ذخیره فایل PKG در دیسک",
        "محل ذخیره فایل‌های PKG دانلود شده را انتخاب کنید.",
        "حذف خودکار فایل PKG پس از نصب موفق.",
        "روشن (پیشنهادی - صرفه‌جویی در فضا)", "خاموش (نگهداری فایل PKG)",
        "برای حمایت و دنبال کردن NextPort کد QR را اسکن کنید:",
        "حمایت از NextPort", "حمایت در Ko-fi", "دنبال در X", "GitHub و نسخه‌ها", "اسکن QR",
        "دانلود در پس‌زمینه شروع شد!", "یک دانلود در حال انجام است", "دانلود متوقف شد", "دانلود ادامه یافت",
        "در حال لغو دانلود...", "لیست حافظه بروزرسانی شد", "فایل PKG حذف شد"
    },
    /* 13 -> ID */
    {
        "Bahasa Indonesia", "ID",
        "Temukan", "Jelajahi", "Unduhan", "Pengaturan",
        "Semua", "Aksi", "Petualangan", "Balapan", "Olahraga", "Terpasang",
        "TERPASANG", "Belum ada game di kategori ini.",
        "Pasang", "Unduh", "Kembali", "Tutup", "Ganti Tab", "Pengaturan", "Kategori", "Ubah",
        "Unduhan", "PENYIMPANAN", "Penyimpanan internal", "Drive USB 0", "tersedia", "terpakai", "Tidak terhubung",
        "Paket Lokal", "Internal (/data/pkg)", "Drive USB 0 (/mnt/usb0)",
        "Tidak ada unduhan atau file .pkg lokal", "Pilih game di Temukan atau Jelajahi untuk memasang.",
        "Tekan X untuk Pasang", "Pasang PKG", "Hapus PKG", "Segarkan", "Jeda", "Lanjutkan", "Batal", "Tutup", "DIJEDA",
        "Pengaturan", "Bahasa konsol", "Musik", "Bahasa", "Unduhan PKG", "Disk Unduhan", "Hapus PKG setelah pasang", "Dukungan & Akun",
        "Aktif", "Nonaktif", "Tanya", "Antrean Langsung PS5", "Simpan ke Disk",
        "Aktifkan atau nonaktifkan musik latar di NextPort Store.",
        "Pilih Bahasa konsol (otomatis) atau bahasa pilihan Anda.",
        "Pilih tindakan saat Anda menekan X pada game.",
        "Tanya setiap kali (Pasang / Unduh)", "Antrean Langsung PS5 (Instan)", "Simpan PKG ke Disk",
        "Pilih lokasi penyimpanan file .pkg yang diunduh.",
        "Hapus file .pkg secara otomatis setelah pemasangan.",
        "Aktif (Disarankan - hemat ruang)", "Nonaktif (Simpan file .pkg)",
        "Pindai kode QR atau gunakan tautan berikut untuk mendukung:",
        "Dukung NextPort", "Dukung di Ko-fi", "Ikuti di X", "GitHub & Rilis", "Pindai QR",
        "Mengunduh di latar belakang!", "Unduhan sudah berjalan", "Unduhan dijeda", "Unduhan dilanjutkan",
        "Membatalkan unduhan...", "Daftar penyimpanan disegarkan", "File PKG lokal dihapus"
    },
    /* 14 -> UR */
    {
        "اردو", "UR",
        "دریافت", "تلاش", "ڈاؤن لوڈز", "ترتیبات",
        "سب", "ایکشن", "ایڈونچر", "ریسنگ", "کھیل", "انسٹال شدہ",
        "انسٹال شدہ", "اس زمرے میں ابھی کوئی گیم نہیں۔",
        "انسٹال", "ڈاؤن لوڈ", "واپس", "بند کریں", "ٹیب بدلیں", "ترتیبات", "زمرہ", "تبدیل کریں",
        "ڈاؤن لوڈز", "اسٹوریج", "اندرونی اسٹوریج", "USB ڈرائیو 0", "خالی", "استعمال شدہ", "منسلک نہیں",
        "مقامی پیکیجز", "اندرونی (/data/pkg)", "USB ڈرائیو 0 (/mnt/usb0)",
        "کوئی ڈاؤن لوڈ یا مقامی PKG فائل نہیں", "انسٹال یا ڈاؤن لوڈ کرنے کے لیے کوئی گیم منتخب کریں۔",
        "انسٹال کے لیے X دبائیں", "PKG انسٹال", "حذف کریں", "تازہ کریں", "روکیں", "جاری رکھیں", "منسوخ", "بند کریں", "رکا ہوا",
        "ترتیبات", "کنسول کی زبان", "میوزک", "زبان", "PKG ڈاؤن لوڈز", "ڈاؤن لوڈ ڈسک", "انسٹال کے بعد PKG حذف", "سپورٹ اور اکاؤنٹس",
        "آن", "آف", "پوچھیں", "براہ راست PS5 قطار", "ڈسک پر محفوظ",
        "NextPort Store میں بیک گراؤنڈ میوزک آن یا آف کریں۔",
        "کنسول کی زبان (خودکار) یا اپنی پسندیدہ زبان منتخب کریں۔",
        "منتخب کریں کہ گیم پر X دبانے سے کیا ہو۔",
        "ہر بار پوچھیں (انسٹال / ڈاؤن لوڈ)", "براہ راست PS5 قطار (فوری)", "PKG ڈسک پر محفوظ کریں",
        "منتخب کریں کہ ڈاؤن لوڈ کردہ PKG فائلیں کہاں محفوظ ہوں۔",
        "انسٹالیشن کے بعد مقامی PKG فائل خودکار حذف کریں۔",
        "آن (تجویز کردہ - جگہ بچاتا ہے)", "آف (PKG فائلیں رکھیں)",
        "NextPort کو سپورٹ اور فالو کرنے کے لیے QR اسکین کریں:",
        "NextPort کو سپورٹ کریں", "Ko-fi پر سپورٹ کریں", "X پر فالو کریں", "GitHub اور ریلیزز", "QR اسکین",
        "پس منظر میں ڈاؤن لوڈ جاری ہے!", "ایک ڈاؤن لوڈ پہلے سے جاری ہے", "ڈاؤن لوڈ روک دیا گیا", "ڈاؤن لوڈ دوبارہ شروع",
        "ڈاؤن لوڈ منسوخ ہو رہا ہے...", "اسٹوریج لسٹ تازہ ہو گئی", "مقامی PKG فائل حذف ہو گئی"
    }
};

/* Map PS5 SCE_SYSTEM_SERVICE_PARAM_ID_LANG integer to our table index (0..14) */
static inline int np_lang_from_ps5_sys(int ps5_lang) {
    switch (ps5_lang) {
        case 4:  return 1;  /* DE */
        case 3:  case 20: return 2;  /* ES / ES-LA */
        case 2:  case 22: return 3;  /* FR / FR-CA */
        case 5:  return 4;  /* IT */
        case 6:  return 5;  /* NL */
        case 16: return 6;  /* PL */
        case 17: return 7;  /* PT-BR */
        case 7:  return 8;  /* PT-PT */
        case 8:  return 9;  /* RU */
        case 19: return 10; /* TR */
        case 21: return 11; /* AR */
        case 27: return 13; /* ID */
        default: return 0;  /* EN */
    }
}

static inline const NpStrings *np_lang_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_table[idx];
}

#endif /* NP_LANG_H */
