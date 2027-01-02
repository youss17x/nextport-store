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
        "Discover", "Browse", "Library", "Settings",
        "All", "Action", "Adventure", "Racing", "Sports", "Installed",
        "INSTALLED", "No games in this category yet.",
        "Install", "Download", "Back", "Close", "Switch Tab", "Settings", "Category", "Change / Apply",
        "Library", "STORAGE", "Internal storage", "USB drive 0", "free", "used", "Not connected",
        "Local Packages", "Internal (/data/pkg)", "USB Drive 0 (/mnt/usb0)",
        "No local .pkg files found", "Select any game in Discover or Browse to install directly.",
        "Press X to Install", "Install PKG", "Delete PKG", "Refresh", "Pause", "Resume", "Cancel", "Dismiss", "PAUSED",
        "Settings", "Console language", "Music", "Language", "PKG Install Mode", "Storage Location", "Delete PKGs after installing", "Support & Accounts",
        "On", "Off", "Ask", "Direct PS5", "Save to Disk",
        "Enable or disable background music inside NextPort Store.",
        "Choose Console language (auto) or pick your preferred language.",
        "Choose what happens when you press X on a game.",
        "Ask before installing", "Direct PS5 (Install)", "Save PKG to Disk (Download)",
        "Select default storage location for local .pkg files.",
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
        "Entdecken", "Stöbern", "Bibliothek", "Optionen",
        "Alle", "Action", "Abenteuer", "Rennen", "Sport", "Installiert",
        "INSTALLIERT", "Noch keine Spiele in dieser Kategorie.",
        "Installieren", "Herunterladen", "Zurück", "Schließen", "Tab wechseln", "Optionen", "Kategorie", "Ändern",
        "Bibliothek", "SPEICHER", "Interner Speicher", "USB-Laufwerk 0", "frei", "belegt", "Nicht verbunden",
        "Lokale Pakete", "Intern (/data/pkg)", "USB-Laufwerk 0 (/mnt/usb0)",
        "Keine lokalen .pkg-Dateien gefunden", "Wähle ein Spiel unter Entdecken oder Stöbern aus.",
        "X zum Installieren", "PKG install.", "Löschen", "Aktualisieren", "Pause", "Fortsetzen", "Abbrechen", "Schließen", "PAUSIERT",
        "Einstellungen", "Konsolensprache", "Musik", "Sprache", "PKG-Installation", "Speicherort", "PKG nach Install. löschen", "Support & Konten",
        "Ein", "Aus", "Fragen", "Direkte PS5-Warteschlange", "Auf Speicher sichern",
        "Hintergrundmusik in NextPort Store ein- oder ausschalten.",
        "Wähle Konsolensprache (automatisch) oder deine bevorzugte Sprache.",
        "Wähle, was beim Drücken von X auf ein Spiel passiert.",
        "Vor der Installation fragen", "Direkte PS5-Warteschlange (Sofort)", "PKG auf Speicher sichern",
        "Wähle den Speicherort für lokale .pkg-Dateien.",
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
        "Descubrir", "Explorar", "Biblioteca", "Ajustes",
        "Todos", "Acción", "Aventura", "Carreras", "Deportes", "Instalados",
        "INSTALADO", "No hay juegos en esta categoría.",
        "Instalar", "Descargar", "Volver", "Cerrar", "Pestaña", "Ajustes", "Categoría", "Cambiar",
        "Biblioteca", "ALMACENAMIENTO", "Almacenamiento interno", "Unidad USB 0", "libres", "usados", "Desconectado",
        "Paquetes locales", "Interno (/data/pkg)", "Unidad USB 0 (/mnt/usb0)",
        "Sin archivos .pkg locales", "Selecciona un juego en Descubrir o Explorar para instalar.",
        "Pulsa X para instalar", "Instalar PKG", "Eliminar", "Actualizar", "Pausar", "Reanudar", "Cancelar", "Cerrar", "PAUSADO",
        "Ajustes", "Idioma de la consola", "Música", "Idioma", "Instalación PKG", "Almacenamiento", "Borrar PKG al instalar", "Soporte y Cuentas",
        "Activado", "Desactivado", "Preguntar", "Cola directa PS5", "Guardar en disco",
        "Activa o desactiva la música de fondo en NextPort Store.",
        "Elige el idioma de la consola (auto) o tu idioma preferido.",
        "Elige qué ocurre al pulsar X en un juego.",
        "Preguntar antes de instalar", "Cola directa PS5 (Instantáneo)", "Guardar PKG en disco",
        "Selecciona el almacenamiento para archivos .pkg locales.",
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
        "Découvrir", "Explorer", "Bibliothèque", "Paramètres",
        "Tous", "Action", "Aventure", "Course", "Sport", "Installés",
        "INSTALLÉ", "Aucun jeu dans cette catégorie.",
        "Installer", "Télécharger", "Retour", "Fermer", "Onglets", "Paramètres", "Catégorie", "Modifier",
        "Bibliothèque", "STOCKAGE", "Stockage interne", "Clé USB 0", "libres", "utilisés", "Non connecté",
        "Paquets locaux", "Interne (/data/pkg)", "Clé USB 0 (/mnt/usb0)",
        "Aucun fichier .pkg local", "Sélectionnez un jeu dans Découvrir ou Explorer pour l'installer.",
        "X pour installer", "Installer PKG", "Supprimer", "Actualiser", "Pause", "Reprendre", "Annuler", "Fermer", "EN PAUSE",
        "Paramètres", "Langue de la console", "Musique", "Langue", "Installation PKG", "Disque de stockage", "Supprimer PKG après install.", "Soutien & Comptes",
        "Activé", "Désactivé", "Demander", "Direct PS5", "Enregistrer sur disque",
        "Activer ou désactiver la musique dans NextPort Store.",
        "Choisissez la langue de la console (auto) ou votre langue.",
        "Choisissez l'action lorsque vous appuyez sur X sur un jeu.",
        "Demander avant d'installer", "Direct PS5 (Installer)", "Enregistrer le PKG sur disque (Télécharger)",
        "Choisissez l'emplacement des fichiers .pkg locaux.",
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
        "Scopri", "Esplora", "Libreria", "Impostazioni",
        "Tutti", "Azione", "Avventura", "Corse", "Sport", "Installati",
        "INSTALLATO", "Nessun gioco in questa categoria.",
        "Installa", "Scarica", "Indietro", "Chiudi", "Cambia scheda", "Impostazioni", "Categoria", "Modifica",
        "Libreria", "ARCHIVIAZIONE", "Archiviazione interna", "Unità USB 0", "liberi", "usati", "Non connesso",
        "Pacchetti locali", "Interno (/data/pkg)", "Unità USB 0 (/mnt/usb0)",
        "Nessun file .pkg locale", "Seleziona un gioco in Scopri o Esplora per installarlo.",
        "Premi X per installare", "Installa PKG", "Elimina", "Aggiorna", "Pausa", "Riprendi", "Annulla", "Chiudi", "IN PAUSA",
        "Impostazioni", "Lingua console", "Musica", "Lingua", "Installazione PKG", "Disco di salvataggio", "Elimina PKG dopo install.", "Supporto e Account",
        "Attivo", "Disattivo", "Chiedi", "Coda diretta PS5", "Salva su disco",
        "Attiva o disattiva la musica di sottofondo in NextPort Store.",
        "Scegli la lingua della console (auto) o la tua lingua preferita.",
        "Scegli cosa succede quando premi X su un gioco.",
        "Chiedi prima di installare", "Coda diretta PS5 (Istantaneo)", "Salva PKG su disco",
        "Scegli la posizione dei file .pkg locali.",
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
        "Ontdekken", "Bladeren", "Bibliotheek", "Instellingen",
        "Alle", "Actie", "Avontuur", "Racen", "Sport", "Geïnstalleerd",
        "GEÏNSTALLEERD", "Nog geen games in deze categorie.",
        "Installeren", "Downloaden", "Terug", "Sluiten", "Tabblad", "Instellingen", "Categorie", "Wijzigen",
        "Bibliotheek", "OPSLAG", "Interne opslag", "USB-station 0", "vrij", "gebruikt", "Niet verbonden",
        "Lokale pakketten", "Intern (/data/pkg)", "USB-station 0 (/mnt/usb0)",
        "Geen lokale .pkg-bestanden", "Kies een game in Ontdekken of Bladeren om te installeren.",
        "Druk op X om te installeren", "Installeer PKG", "Verwijderen", "Vernieuwen", "Pauzeren", "Hervatten", "Annuleren", "Sluiten", "GEPAUZEERD",
        "Instellingen", "Consoletaal", "Muziek", "Taal", "PKG-installatie", "Opslagschijf", "PKG verwijderen na install.", "Steun & Accounts",
        "Aan", "Uit", "Vragen", "Directe PS5-wachtrij", "Opslaan op schijf",
        "Achtergrondmuziek in NextPort Store in- of uitschakelen.",
        "Kies Consoletaal (automatisch) of je gewenste taal.",
        "Kies wat er gebeurt wanneer je op X drukt bij een game.",
        "Vragen voor installatie", "Directe PS5-wachtrij (Direct)", "PKG opslaan op schijf",
        "Kies opslaglocatie voor lokale .pkg-bestanden.",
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
        "Odkrywaj", "Przeglądaj", "Biblioteka", "Ustawienia",
        "Wszystkie", "Akcja", "Przygoda", "Wyścigi", "Sport", "Zainstalowane",
        "ZAINSTALOWANO", "Brak gier w tej kategorii.",
        "Zainstaluj", "Pobierz", "Wstecz", "Zamknij", "Zakładka", "Ustawienia", "Kategoria", "Zmień",
        "Biblioteka", "PAMIĘĆ", "Pamięć wewnętrzna", "Dysk USB 0", "wolne", "zajęte", "Niepodłączony",
        "Lokalne pakiety", "Wewnętrzna (/data/pkg)", "Dysk USB 0 (/mnt/usb0)",
        "Brak lokalnych plików .pkg", "Wybierz grę w Odkrywaj lub Przeglądaj, aby zainstalować.",
        "Naciśnij X, aby zainstalować", "Zainstaluj PKG", "Usuń PKG", "Odśwież", "Pauza", "Wznów", "Anuluj", "Zamknij", "WSTRZYMANO",
        "Ustawienia", "Język konsoli", "Muzyka", "Język", "Instalacja PKG", "Dysk docelowy", "Usuń PKG po instalacji", "Wsparcie i Konta",
        "Wł.", "Wył.", "Pytaj", "Bezpośrednia kolejka PS5", "Zapisz na dysku",
        "Włącz lub wyłącz muzykę w tle w NextPort Store.",
        "Wybierz język konsoli (auto) lub preferowany język.",
        "Wybierz, co się stanie po naciśnięciu X na grze.",
        "Pytaj przed instalacją", "Bezpośrednia kolejka PS5", "Zapisz PKG na dysku",
        "Wybierz lokalizację lokalnych plików .pkg.",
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
        "Descobrir", "Explorar", "Biblioteca", "Ajustes",
        "Todos", "Ação", "Aventura", "Corrida", "Esportes", "Instalados",
        "INSTALADO", "Nenhum jogo nesta categoria.",
        "Instalar", "Baixar", "Voltar", "Fechar", "Trocar aba", "Ajustes", "Categoria", "Alterar",
        "Biblioteca", "ARMAZENAMENTO", "Armazenamento interno", "Unidade USB 0", "livres", "usados", "Desconectado",
        "Pacotes locais", "Interno (/data/pkg)", "Unidade USB 0 (/mnt/usb0)",
        "Nenhum arquivo .pkg local", "Selecione um jogo em Descobrir ou Explorar para instalar.",
        "Pressione X para instalar", "Instalar PKG", "Excluir", "Atualizar", "Pausar", "Retomar", "Cancelar", "Fechar", "PAUSADO",
        "Ajustes", "Idioma do console", "Música", "Idioma", "Instalação PKG", "Armazenamento", "Excluir PKG após instalar", "Suporte e Contas",
        "Ligado", "Desligado", "Perguntar", "Fila direta PS5", "Salvar no disco",
        "Ative ou desative a música de fundo no NextPort Store.",
        "Escolha o idioma do console (auto) ou seu idioma preferido.",
        "Escolha o que acontece ao pressionar X em um jogo.",
        "Perguntar antes de instalar", "Fila direta PS5 (Instantâneo)", "Salvar PKG no disco",
        "Escolha o local dos arquivos .pkg locais.",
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
        "Descobrir", "Explorar", "Biblioteca", "Definições",
        "Todos", "Ação", "Aventura", "Corridas", "Desporto", "Instalados",
        "INSTALADO", "Nenhum jogo nesta categoria.",
        "Instalar", "Transferir", "Voltar", "Fechar", "Mudar aba", "Definições", "Categoria", "Alterar",
        "Biblioteca", "ARMAZENAMENTO", "Armazenamento interno", "Unidade USB 0", "livres", "usados", "Desligado",
        "Pacotes locais", "Interno (/data/pkg)", "Unidade USB 0 (/mnt/usb0)",
        "Sem ficheiros .pkg locais", "Selecione um jogo em Descobrir ou Explorar para instalar.",
        "Prima X para instalar", "Instalar PKG", "Eliminar", "Atualizar", "Pausar", "Retomar", "Cancelar", "Fechar", "EM PAUSA",
        "Definições", "Idioma da consola", "Música", "Idioma", "Instalação PKG", "Disco de destino", "Eliminar PKG após instalar", "Apoio e Contas",
        "Ligado", "Desligado", "Perguntar", "Fila direta PS5", "Guardar no disco",
        "Ative ou desative a música de fundo na NextPort Store.",
        "Escolha o idioma da consola (auto) ou o seu idioma preferido.",
        "Escolha o que acontece ao premir X num jogo.",
        "Perguntar antes de instalar", "Fila direta PS5 (Instantâneo)", "Guardar PKG no disco",
        "Escolha a localização dos ficheiros .pkg locais.",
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
        "Обзор", "Каталог", "Библиотека", "Настройки",
        "Все", "Экшен", "Приключения", "Гонки", "Спорт", "Установлено",
        "УСТАНОВЛЕНО", "В этой категории пока нет игр.",
        "Установить", "Скачать", "Назад", "Закрыть", "Вкладки", "Настройки", "Категория", "Изменить",
        "Библиотека", "ХРАНИЛИЩЕ", "Внутренняя память", "USB-диск 0", "свободно", "занято", "Не подключён",
        "Локальные пакеты", "Внутренняя (/data/pkg)", "USB-диск 0 (/mnt/usb0)",
        "Нет локальных .pkg файлов", "Выберите игру в Обзоре или Каталоге для установки.",
        "Нажмите X для установки", "Установить PKG", "Удалить", "Обновить", "Пауза", "Продолжить", "Отмена", "Скрыть", "ПАУЗА",
        "Настройки", "Язык консоли", "Музыка", "Язык", "Установка PKG", "Хранилище", "Удалять PKG после установки", "Поддержка и Аккаунты",
        "Вкл", "Выкл", "Спрашивать", "Очередь PS5", "Сохранить на диск",
        "Включить или выключить фоновую музыку в NextPort Store.",
        "Выберите язык консоли (авто) или нужный язык интерфейса.",
        "Выберите действие при нажатии X на игре.",
        "Спрашивать перед установкой", "Очередь PS5 (Мгновенная установка)", "Сохранить PKG на диск",
        "Выберите диск для локальных файлов .pkg.",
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
        "Keşfet", "Göz At", "Kitaplık", "Ayarlar",
        "Tümü", "Aksiyon", "Macera", "Yarış", "Spor", "Yüklü",
        "YÜKLÜ", "Bu kategoride henüz oyun yok.",
        "Yükle", "İndir", "Geri", "Kapat", "Sekme Değiştir", "Ayarlar", "Kategori", "Değiştir",
        "Kitaplık", "DEPOLAMA", "Dahili depolama", "USB sürücü 0", "boş", "kullanılan", "Bağlı değil",
        "Yerel Paketler", "Dahili (/data/pkg)", "USB Sürücü 0 (/mnt/usb0)",
        "Yerel .pkg dosyası bulunamadı", "Yüklemek için Keşfet veya Göz At bölümünden bir oyun seçin.",
        "Yüklemek için X'e basın", "PKG Yükle", "PKG Sil", "Yenile", "Duraklat", "Devam Et", "İptal", "Kapat", "DURAKLATILDI",
        "Ayarlar", "Konsol dili", "Müzik", "Dil", "PKG Kurulumu", "Depolama Diski", "Yüklemeden sonra PKG sil", "Destek ve Hesaplar",
        "Açık", "Kapalı", "Sor", "Doğrudan PS5 Kuyruğu", "Diske Kaydet",
        "NextPort Store içindeki arka plan müziğini açın veya kapatın.",
        "Konsol dilini (otomatik) veya tercih ettiğiniz dili seçin.",
        "Bir oyunda X tuşuna bastığınızda ne olacağını seçin.",
        "Yüklemeden önce sor", "Doğrudan PS5 Kuyruğu (Anında)", "PKG'yi Diske Kaydet",
        "Yerel .pkg dosyalarının depolama konumunu seçin.",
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
        "اكتشف", "تصفح", "المكتبة", "الإعدادات",
        "الكل", "أكشن", "مغامرات", "سباقات", "رياضة", "المثبتة",
        "مثبتة", "لا توجد ألعاب في هذا التصنيف حالياً.",
        "تثبيت", "تحميل", "رجوع", "إغلاق", "تبديل القائمة", "الإعدادات", "التصنيف", "تغيير",
        "المكتبة", "التخزين", "التخزين الداخلي", "قرص USB 0", "متاحة", "مستخدمة", "غير متصل",
        "الملفات المحلية", "داخلي (/data/pkg)", "قرص USB 0 (/mnt/usb0)",
        "لا توجد ملفات PKG محلية", "اختر أي لعبة من اكتشف أو تصفح للتثبيت المباشر.",
        "اضغط X للتثبيت", "تثبيت", "حذف", "تحديث", "إيقاف مؤقت", "استكمال", "إلغاء", "إخفاء", "متوقف مؤقتاً",
        "الإعدادات", "لغة النظام", "الموسيقى", "اللغة", "طريقة التثبيت", "قرص التخزين", "حذف الملف بعد التثبيت", "الدعم والحسابات",
        "تشغيل", "إيقاف", "سؤال كل مرة", "مباشر PS5", "حفظ على القرص",
        "تشغيل أو إيقاف الموسيقى داخل متجر NextPort.",
        "اختر لغة النظام (تلقائي) أو اختر لغتك المفضلة.",
        "اختر ما يحدث عند الضغط على X على أي لعبة.",
        "سؤال قبل التثبيت", "مباشر PS5 (تثبيت)", "حفظ ملف PKG على القرص (تحميل)",
        "اختر موقع التخزين لملفات PKG المحلية.",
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
        "کشف", "مرور", "کتابخانه", "تنظیمات",
        "همه", "اکشن", "ماجراجویی", "مسابقه‌ای", "ورزشی", "نصب‌شده",
        "نصب‌شده", "هنوز بازی در این دسته وجود ندارد.",
        "نصب", "دانلود", "بازگشت", "بستن", "تغییر تب", "تنظیمات", "دسته‌بندی", "تغییر",
        "کتابخانه", "فضای ذخیره", "حافظه داخلی", "درایو USB 0", "آزاد", "استفاده شده", "متصل نیست",
        "فایل‌های محلی", "داخلی (/data/pkg)", "درایو USB 0 (/mnt/usb0)",
        "هیچ فایل PKG محلی وجود ندارد", "برای نصب مستقیم یک بازی را از کشف یا مرور انتخاب کنید.",
        "X برای نصب", "نصب PKG", "حذف", "بروزرسانی", "توقف", "ادامه", "لغو", "بستن", "متوقف",
        "تنظیمات", "زبان کنسول", "موسیقی", "زبان", "نصب PKG", "محل ذخیره", "حذف PKG پس از نصب", "حمایت و حساب‌ها",
        "روشن", "خاموش", "پرسیدن", "صف مستقیم PS5", "ذخیره در دیسک",
        "روشن یا خاموش کردن موسیقی پس‌زمینه در NextPort Store.",
        "زبان کنسول (خودکار) یا زبان دلخواه خود را انتخاب کنید.",
        "انتخاب کنید با زدن X روی بازی چه اتفاقی بیفتد.",
        "قبل از نصب بپرس", "صف مستقیم PS5 (نصب فوری)", "ذخیره فایل PKG در دیسک",
        "محل ذخیره فایل‌های PKG محلی را انتخاب کنید.",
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
        "Temukan", "Jelajahi", "Pustaka", "Pengaturan",
        "Semua", "Aksi", "Petualangan", "Balapan", "Olahraga", "Terpasang",
        "TERPASANG", "Belum ada game di kategori ini.",
        "Pasang", "Unduh", "Kembali", "Tutup", "Ganti Tab", "Pengaturan", "Kategori", "Ubah",
        "Pustaka", "PENYIMPANAN", "Penyimpanan internal", "Drive USB 0", "tersedia", "terpakai", "Tidak terhubung",
        "Paket Lokal", "Internal (/data/pkg)", "Drive USB 0 (/mnt/usb0)",
        "Tidak ada file .pkg lokal", "Pilih game di Temukan atau Jelajahi untuk memasang.",
        "Tekan X untuk Pasang", "Pasang PKG", "Hapus PKG", "Segarkan", "Jeda", "Lanjutkan", "Batal", "Tutup", "DIJEDA",
        "Pengaturan", "Bahasa konsol", "Musik", "Bahasa", "Mode Pasang PKG", "Lokasi Penyimpanan", "Hapus PKG setelah pasang", "Dukungan & Akun",
        "Aktif", "Nonaktif", "Tanya", "Antrean Langsung PS5", "Simpan ke Disk",
        "Aktifkan atau nonaktifkan musik latar di NextPort Store.",
        "Pilih Bahasa konsol (otomatis) atau bahasa pilihan Anda.",
        "Pilih tindakan saat Anda menekan X pada game.",
        "Tanya sebelum memasang", "Antrean Langsung PS5 (Instan)", "Simpan PKG ke Disk",
        "Pilih lokasi penyimpanan file .pkg lokal.",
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
        "دریافت", "تلاش", "لائبریری", "ترتیبات",
        "سب", "ایکشن", "ایڈونچر", "ریسنگ", "کھیل", "انسٹال شدہ",
        "انسٹال شدہ", "اس زمرے میں ابھی کوئی گیم نہیں۔",
        "انسٹال", "ڈاؤن لوڈ", "واپس", "بند کریں", "ٹیب بدلیں", "ترتیبات", "زمرہ", "تبدیل کریں",
        "لائبریری", "اسٹوریج", "اندرونی اسٹوریج", "USB ڈرائیو 0", "خالی", "استعمال شدہ", "منسلک نہیں",
        "مقامی پیکیجز", "اندرونی (/data/pkg)", "USB ڈرائیو 0 (/mnt/usb0)",
        "کوئی مقامی PKG فائل نہیں ملی", "براہ راست انسٹال کے لیے کوئی گیم منتخب کریں۔",
        "انسٹال کے لیے X دبائیں", "PKG انسٹال", "حذف کریں", "تازہ کریں", "روکیں", "جاری رکھیں", "منسوخ", "بند کریں", "رکا ہوا",
        "ترتیبات", "کنسول کی زبان", "میوزک", "زبان", "PKG انسٹال موڈ", "اسٹوریج ڈسک", "انسٹال کے بعد PKG حذف", "سپورٹ اور اکاؤنٹس",
        "آن", "آف", "پوچھیں", "براہ راست PS5 قطار", "ڈسک پر محفوظ",
        "NextPort Store میں بیک گراؤنڈ میوزک آن یا آف کریں۔",
        "کنسول کی زبان (خودکار) یا اپنی پسندیدہ زبان منتخب کریں۔",
        "منتخب کریں کہ گیم پر X دبانے سے کیا ہو۔",
        "انسٹال کرنے سے پہلے پوچھیں", "براہ راست PS5 قطار (فوری)", "PKG ڈسک پر محفوظ کریں",
        "مقامی PKG فائلوں کے لیے اسٹوریج منتخب کریں۔",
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

typedef struct {
    const char *cat_updates;
    const char *btn_launch;
    const char *btn_launch_game;
    const char *btn_info;
    const char *btn_search;
    const char *btn_check_update;
    const char *btn_test_conn;
    const char *btn_update;
    const char *btn_update_now;
    const char *btn_later;
    const char *btn_retry;
    const char *btn_retest;
    const char *btn_done;
    const char *btn_clear;
    const char *lbl_about_port;
    const char *lbl_changelog;
    const char *lbl_whats_new;
    const char *lbl_net_diag;
    const char *lbl_primary_srv;
    const char *lbl_fallback_mir;
    const char *lbl_bg_helper;
    const char *lbl_downloading;
    const char *lbl_search_title;
    const char *lbl_update_req;
    const char *lbl_update_avail;
} NpLangExtra;

static const NpLangExtra k_lang_extra[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    {
        "Updates", "Launch", "Launch Game", "Info", "Search", "Check Update", "Test Connection",
        "Update", "Update Now", "Later", "Retry", "Retest", "Done", "Clear",
        "About This Port:", "Port Changelog & Notes:", "What's New:", "Network Diagnostics",
        "Primary Server", "Fallback Mirror", "Background Helper", "Downloading",
        "Search by Name or Title ID", "Update Required", "New Update Available"
    },
    /* 1 -> DE */
    {
        "Updates", "Starten", "Spiel starten", "Info", "Suchen", "Nach Update suchen", "Verbindung testen",
        "Update", "Jetzt aktualisieren", "Später", "Erneut versuchen", "Erneut testen", "Fertig", "Löschen",
        "Über diesen Port:", "Änderungen & Hinweise:", "Neuigkeiten:", "Netzwerkdiagnose",
        "Hauptserver", "Backup-Server", "Hintergrunddienst", "Herunterladen",
        "Nach Name oder Title ID suchen", "Update erforderlich", "Neues Update verfügbar"
    },
    /* 2 -> ES */
    {
        "Actualizaciones", "Iniciar", "Iniciar juego", "Info", "Buscar", "Buscar actualización", "Probar conexión",
        "Actualizar", "Actualizar ahora", "Más tarde", "Reintentar", "Probar de nuevo", "Listo", "Borrar",
        "Sobre este port:", "Cambios y notas:", "Novedades:", "Diagnóstico de red",
        "Servidor principal", "Servidor alternativo", "Servicio en segundo plano", "Descargando",
        "Buscar por nombre o Title ID", "Actualización requerida", "Nueva actualización disponible"
    },
    /* 3 -> FR */
    {
        "Mises à jour", "Lancer", "Lancer le jeu", "Infos", "Rechercher", "Vérifier MÀJ", "Tester connexion",
        "Mettre à jour", "Mettre à jour", "Plus tard", "Réessayer", "Retester", "Terminer", "Effacer",
        "À propos de ce port :", "Notes de mise à jour :", "Nouveautés :", "Diagnostic réseau",
        "Serveur principal", "Serveur miroir", "Service en arrière-plan", "Téléchargement",
        "Rechercher par nom ou Title ID", "Mise à jour requise", "Nouvelle mise à jour disponible"
    },
    /* 4 -> IT */
    {
        "Aggiornamenti", "Avvia", "Avvia gioco", "Info", "Cerca", "Cerca aggiornamenti", "Test connessione",
        "Aggiorna", "Aggiorna ora", "Più tardi", "Riprova", "Ritesta", "Fatto", "Cancella",
        "Info su questo port:", "Novità e note:", "Novità:", "Diagnostica di rete",
        "Server principale", "Server secondario", "Servizio in background", "Download",
        "Cerca per nome o Title ID", "Aggiornamento richiesto", "Nuovo aggiornamento disponibile"
    },
    /* 5 -> NL */
    {
        "Updates", "Starten", "Spel starten", "Info", "Zoeken", "Zoek updates", "Verbinding testen",
        "Updaten", "Nu updaten", "Later", "Opnieuw", "Opnieuw testen", "Klaar", "Wissen",
        "Over deze port:", "Wijzigingen & notities:", "Nieuw:", "Netwerkdiagnose",
        "Hoofdserver", "Back-upserver", "Achtergrondservice", "Downloaden",
        "Zoek op naam of Title ID", "Update vereist", "Nieuwe update beschikbaar"
    },
    /* 6 -> PL */
    {
        "Aktualizacje", "Uruchom", "Uruchom grę", "Info", "Szukaj", "Sprawdź aktualizacje", "Test połączenia",
        "Aktualizuj", "Aktualizuj teraz", "Później", "Ponów", "Testuj ponownie", "Gotowe", "Wyczyść",
        "O tym porcie:", "Lista zmian i uwagi:", "Co nowego:", "Diagnostyka sieci",
        "Serwer główny", "Serwer zapasowy", "Usługa w tle", "Pobieranie",
        "Szukaj po nazwie lub Title ID", "Wymagana aktualizacja", "Dostępna nowa aktualizacja"
    },
    /* 7 -> PT-BR */
    {
        "Atualizações", "Iniciar", "Iniciar jogo", "Info", "Buscar", "Verificar atualização", "Testar conexão",
        "Atualizar", "Atualizar agora", "Depois", "Tentar novamente", "Testar novamente", "Concluir", "Limpar",
        "Sobre este port:", "Notas e alterações:", "Novidades:", "Diagnóstico de rede",
        "Servidor principal", "Servidor alternativo", "Serviço em segundo plano", "Baixando",
        "Buscar por nome ou Title ID", "Atualização obrigatória", "Nova atualização disponível"
    },
    /* 8 -> PT-PT */
    {
        "Atualizações", "Iniciar", "Iniciar jogo", "Info", "Procurar", "Verificar atualização", "Testar ligação",
        "Atualizar", "Atualizar agora", "Mais tarde", "Tentar novamente", "Testar novamente", "Concluir", "Limpar",
        "Sobre este port:", "Alterações e notas:", "Novidades:", "Diagnóstico de rede",
        "Servidor principal", "Servidor alternativo", "Serviço em segundo plano", "A transferir",
        "Procurar por nome ou Title ID", "Atualização obrigatória", "Nova atualização disponível"
    },
    /* 9 -> RU */
    {
        "Обновления", "Запуск", "Запустить игру", "Инфо", "Поиск", "Проверить обновления", "Тест сети",
        "Обновить", "Обновить сейчас", "Позже", "Повторить", "Повторить тест", "Готово", "Очистить",
        "Об этом порте:", "Изменения и заметки:", "Что нового:", "Диагностика сети",
        "Основной сервер", "Резервный сервер", "Фоновая служба", "Загрузка",
        "Поиск по названию или Title ID", "Требуется обновление", "Доступно обновление"
    },
    /* 10 -> TR */
    {
        "Güncellemeler", "Başlat", "Oyunu Başlat", "Bilgi", "Ara", "Güncelleme Kontrol", "Bağlantıyı Test Et",
        "Güncelle", "Şimdi Güncelle", "Sonra", "Tekrar Dene", "Tekrar Test Et", "Tamam", "Temizle",
        "Bu Port Hakkında:", "Değişiklikler ve Notlar:", "Yenilikler:", "Ağ Tanılama",
        "Ana Sunucu", "Yedek Sunucu", "Arka Plan Hizmeti", "İndiriliyor",
        "İsim veya Title ID ile Ara", "Güncelleme Gerekli", "Yeni Güncelleme Mevcut"
    },
    /* 11 -> AR */
    {
        "التحديثات", "تشغيل", "تشغيل اللعبة", "التفاصيل", "بحث", "تحقق من التحديث", "فحص الاتصال",
        "تحديث", "حدّث الآن", "لاحقاً", "إعادة المحاولة", "إعادة الفحص", "تم", "مسح",
        "عن هذا البورت:", "تغييرات وملاحظات البورت:", "ما الجديد:", "فحص الشبكة",
        "السيرفر الرئيسي", "السيرفر الاحتياطي", "الخدمة الخلفية", "جاري التحميل",
        "ابحث بالاسم أو معرف اللعبة", "تحديث إجباري", "تحديث جديد متوفر"
    },
    /* 12 -> FA */
    {
        "به‌روزرسانی‌ها", "اجرا", "اجرای بازی", "اطلاعات", "جستجو", "بررسی آپدیت", "تست اتصال",
        "آپدیت", "آپدیت اکنون", "بعداً", "تلاش مجدد", "تست مجدد", "تأیید", "پاک کردن",
        "درباره این پورت:", "تغییرات و نکات:", "تازه‌ها:", "بررسی شبکه",
        "سرور اصلی", "سرور پشتیبان", "سرویس پس‌زمینه", "در حال دانلود",
        "جستجو با نام یا Title ID", "آپدیت اجباری", "آپدیت جدید موجود است"
    },
    /* 13 -> ID */
    {
        "Pembaruan", "Jalankan", "Jalankan Game", "Info", "Cari", "Cek Pembaruan", "Tes Koneksi",
        "Perbarui", "Perbarui Sekarang", "Nanti", "Coba Lagi", "Tes Ulang", "Selesai", "Hapus",
        "Tentang Port Ini:", "Catatan & Perubahan:", "Yang Baru:", "Diagnostik Jaringan",
        "Server Utama", "Server Cadangan", "Layanan Latar", "Mengunduh",
        "Cari berdasarkan Nama atau Title ID", "Pembaruan Wajib", "Pembaruan Baru Tersedia"
    },
    /* 14 -> UR */
    {
        "اپ ڈیٹس", "چلائیں", "گیم چلائیں", "معلومات", "تلاش", "اپ ڈیٹ چیک", "کنکشن ٹیسٹ",
        "اپ ڈیٹ", "ابھی اپ ڈیٹ کریں", "بعد میں", "دوبارہ کوشش", "دوبارہ ٹیسٹ", "مکمل", "صاف کریں",
        "اس پورٹ کے بارے میں:", "تبدیلیاں اور نوٹس:", "نیا کیا ہے:", "نیٹ ورک جانچ",
        "مرکزی سرور", "بیک اپ سرور", "بیک گراؤنڈ سروس", "ڈاؤن لوڈ جاری",
        "نام یا Title ID سے تلاش کریں", "اپ ڈیٹ ضروری ہے", "نئی اپ ڈیٹ دستیاب ہے"
    }
};

static inline const NpStrings *np_lang_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_table[idx];
}

static inline const NpLangExtra *np_lang_extra_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_extra[idx];
}

typedef struct {
    const char *btn_manage;
    const char *title_manage;
    const char *opt_clear_cache;
    const char *opt_clear_cache_sub;
    const char *opt_uninst_only;
    const char *opt_uninst_only_sub;
    const char *opt_uninst_keep;
    const char *opt_uninst_keep_sub;
    const char *opt_uninst_full;
    const char *opt_uninst_full_sub;
} NpLangManage;

static const NpLangManage k_lang_manage[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    { "Manage / Delete", "Manage Game",
      "Clear Game Cache", "Deletes DXVK shader cache & logs (fixes boot crashes; keeps game & saves)",
      "Uninstall Game Only", "Removes PS5 app only (keeps /data folder & all saves)",
      "Uninstall + Clean Data (Keep Saves)", "Removes app & runtime data while keeping save files intact",
      "Full Clean Uninstall", "Removes app and deletes /data folder completely (nothing remains)" },
    /* 1 -> DE */
    { "Verwalten / Löschen", "Spiel verwalten",
      "Spiel-Cache leeren", "Löscht DXVK-Shader-Cache & Logs (behält Spiel & Spielstände)",
      "Nur Spiel deinstallieren", "Entfernt nur die PS5-App (behält /data & Spielstände)",
      "Deinstallieren + Daten löschen (Saves behalten)", "Entfernt App & Runtime-Daten, behält Spielstände",
      "Vollständig sauber löschen", "Entfernt App und löscht /data komplett" },
    /* 2 -> ES */
    { "Gestionar / Borrar", "Gestionar juego",
      "Borrar caché del juego", "Borra caché de shaders DXVK y logs (mantiene juego y partidas)",
      "Desinstalar solo el juego", "Elimina solo la app de PS5 (mantiene /data y partidas)",
      "Desinstalar + Limpiar datos (Guardar partidas)", "Elimina app y datos de Wine manteniendo las partidas",
      "Desinstalación limpia total", "Elimina app y borra /data por completo" },
    /* 3 -> FR */
    { "Gérer / Supprimer", "Gérer le jeu",
      "Vider le cache du jeu", "Supprime le cache DXVK et les logs (garde le jeu et sauvegardes)",
      "Désinstaller le jeu seul", "Supprime l'app PS5 uniquement (garde /data et sauvegardes)",
      "Désinstaller + Nettoyer (Garder sauvegardes)", "Supprime l'app et les données Wine en gardant les sauvegardes",
      "Suppression complète propre", "Supprime l'app et tout le dossier /data" },
    /* 4 -> IT */
    { "Gestisci / Elimina", "Gestisci gioco",
      "Svuota cache del gioco", "Elimina cache shader DXVK e log (mantiene gioco e salvataggi)",
      "Disinstalla solo il gioco", "Rimuove solo l'app PS5 (mantiene /data e salvataggi)",
      "Disinstalla + Pulisci dati (Tieni salvataggi)", "Rimuove app e dati Wine mantenendo i salvataggi",
      "Rimozione completa pulita", "Rimuove app ed elimina completamente /data" },
    /* 5 -> NL */
    { "Beheren / Verwijderen", "Spel beheren",
      "Spelcache wissen", "Wist DXVK-shadercache & logs (behoudt spel & saves)",
      "Alleen spel verwijderen", "Verwijdert alleen PS5-app (behoudt /data & saves)",
      "Verwijderen + Data wissen (Saves behouden)", "Verwijdert app & Wine-data, behoudt saves",
      "Volledig schoon verwijderen", "Verwijdert app en wist /data volledig" },
    /* 6 -> PL */
    { "Zarządzaj / Usuń", "Zarządzaj grą",
      "Wyczyść pamięć podręczną", "Usuwa cache shaderów DXVK i logi (zachowuje grę i zapisy)",
      "Odinstaluj tylko grę", "Usuwa tylko aplikację PS5 (zachowuje /data i zapisy)",
      "Odinstaluj + Wyczyść dane (Zachowaj zapisy)", "Usuwa grę i dane Wine, zachowując zapisy",
      "Pełne czyste usunięcie", "Usuwa aplikację i cały folder /data" },
    /* 7 -> PT-BR */
    { "Gerenciar / Excluir", "Gerenciar jogo",
      "Limpar cache do jogo", "Apaga cache de shaders DXVK e logs (mantém jogo e saves)",
      "Desinstalar apenas o jogo", "Remove apenas o app PS5 (mantém /data e saves)",
      "Desinstalar + Limpar dados (Manter saves)", "Remove app e dados Wine mantendo os saves",
      "Desinstalação limpa total", "Remove app e apaga /data completamente" },
    /* 8 -> PT-PT */
    { "Gerir / Eliminar", "Gerir jogo",
      "Limpar cache do jogo", "Apaga cache DXVK e registos (mantém jogo e gravações)",
      "Desinstalar apenas o jogo", "Remove apenas a app PS5 (mantém /data e gravações)",
      "Desinstalar + Limpar dados (Manter gravações)", "Remove app e dados Wine mantendo as gravações",
      "Remoção limpa completa", "Remove app e elimina /data por completo" },
    /* 9 -> RU */
    { "Управление / Удалить", "Управление игрой",
      "Очистить кэш игры", "Удаляет кэш шейдеров DXVK и логи (игра и сохранения остаются)",
      "Удалить только игру", "Удаляет только приложение PS5 (/data и сохранения остаются)",
      "Удалить + Очистить данные (Оставить сейвы)", "Удаляет игру и данные Wine, сохраняя прогресс",
      "Полное чистое удаление", "Удаляет игру и полностью стирает папку /data" },
    /* 10 -> TR */
    { "Yönet / Sil", "Oyunu Yönet",
      "Oyun Önbelleğini Temizle", "DXVK shader önbelleğini ve logları siler (oyun ve kayıtlar kalır)",
      "Sadece Oyunu Kaldır", "Sadece PS5 uygulamasını kaldırır (/data ve kayıtlar kalır)",
      "Kaldır + Verileri Temizle (Kayıtları Koru)", "Uygulamayı ve Wine verilerini siler, kayıtları korur",
      "Tam Temiz Kaldırma", "Uygulamayı ve /data klasörünü tamamen siler" },
    /* 11 -> AR */
    { "إدارة / حذف", "إدارة اللعبة",
      "مسح كاش اللعبة فقط", "يحذف كاش الشيدر (DXVK) والسجلات لحل مشاكل الإقلاع (يبقي اللعبة والتخزينات)",
      "حذف عادي (بدون حذف Data)", "يحذف اللعبة فقط ويبقي مجلد /data والتخزينات كاملة",
      "حذف + تنظيف Data مع حفظ التخزينات", "يحذف اللعبة وبيانات Wine مع الإبقاء على ملفات الـ Saves سليمة",
      "حذف كلي نظيف بالكامل", "يحذف اللعبة ومجلد /data نهائياً لا يبقى منها أي أثر" },
    /* 12 -> FA */
    { "مدیریت / حذف", "مدیریت بازی",
      "پاک کردن کش بازی", "کش شیدر DXVK و لاگ‌ها را پاک می‌کند (بازی و سیوها می‌مانند)",
      "حذف عادی بازی", "فقط برنامه PS5 حذف می‌شود (/data و سیوها می‌مانند)",
      "حذف + پاکسازی داده (حفظ سیوها)", "بازی و داده‌های Wine حذف می‌شوند و سیوها حفظ می‌شوند",
      "حذف کامل و پاک", "بازی و پوشه /data به طور کامل حذف می‌شوند" },
    /* 13 -> ID */
    { "Kelola / Hapus", "Kelola Game",
      "Hapus Cache Game", "Menghapus cache shader DXVK & log (game & save tetap aman)",
      "Hapus Game Saja", "Menghapus app PS5 saja (/data & save tetap aman)",
      "Hapus + Bersihkan Data (Simpan Save)", "Menghapus app & data Wine sambil menjaga file save",
      "Hapus Bersih Total", "Menghapus app dan folder /data sepenuhnya" },
    /* 14 -> UR */
    { "مینج / حذف کریں", "گیم مینج کریں",
      "گیم کیش صاف کریں", "DXVK شیڈر کیش اور لاگز صاف کرتا ہے (گیم اور سیو محفوظ رہتے ہیں)",
      "صرف گیم حذف کریں", "صرف PS5 ایپ ہٹاتا ہے (/data اور سیو محفوظ رہتے ہیں)",
      "حذف + ڈیٹا صاف (سیو محفوظ رکھیں)", "ایپ اور Wine ڈیٹا ہٹاتا ہے جبکہ سیو فائلیں محفوظ رہتی ہیں",
      "مکمل صاف حذف", "ایپ اور /data فولڈر مکمل طور پر حذف کرتا ہے" }
};

static inline const NpLangManage *np_lang_manage_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_manage[idx];
}

typedef struct {
    const char *badge_news;
    const char *badge_soon;
    const char *badge_coming_soon;
    const char *lbl_coming_soon;
    const char *toast_coming_soon;
    const char *opt_send_report;
    const char *opt_sending_report;
    const char *opt_send_report_sub;
    const char *opt_repair;
    const char *opt_repair_sub;
    const char *opt_safe_dxvk;
    const char *opt_safe_dxvk_sub;
    const char *btn_send_dl_log;
    const char *btn_sending;
    const char *toast_no_log;
    const char *toast_sending;
    const char *cat_favorites;
    const char *btn_fav_add;
    const char *btn_fav_rem;
    const char *badge_update;
    const char *btn_mods;
    const char *btn_install_mod;
    const char *btn_remove_mod;
} NpLangV6;

static const NpLangV6 k_lang_v6[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    { "NEWS", "SOON", "COMING SOON", "Coming Soon", "Coming Soon to NextPort Store!",
      "Send Crash Report", "Sending Crash Report...",
      "Only use if this game crashed or failed to launch (sends log + PS5 FW)",
      "Repair Game (Reset Prefix & Cache — Keep Saves)",
      "Clears shader cache, logs & Wine registry while keeping all save files intact",
      "Enable Safe DXVK Mode (Compatibility Fix)",
      "Writes low-overhead dxvk.conf (2 threads, async) to fix boot crashes on 14.x",
      "Send DL Log", "Sending...",
      "Launch the game once first to generate a log", "Sending crash report...",
      "Favorites", "Favorite", "Unfavorite", "UPDATE",
      "Add-ons", "Install Add-on", "Remove Add-on" },
    /* 1 -> DE */
    { "NEU", "BALD", "DEMNÄCHST", "Demnächst", "Bald im NextPort Store verfügbar!",
      "Absturzbericht senden", "Sende Bericht...",
      "Nur senden, wenn das Spiel abgestürzt ist oder nicht startet (Log + PS5 FW)",
      "Spiel reparieren (Prefix & Cache — Saves behalten)",
      "Löscht Shader-Cache, Logs & Wine-Registry, behält alle Spielstände",
      "Sicheren DXVK-Modus aktivieren (Kompatibilität)",
      "Erstellt leichte dxvk.conf (2 Threads, Async) gegen Startabstürze",
      "DL-Log senden", "Sende...",
      "Starte das Spiel zuerst einmal, um ein Log zu erstellen", "Sende Absturzbericht...",
      "Favoriten", "Favorit", "Entfernen", "UPDATE",
      "Add-ons", "Installieren", "Entfernen" },
    /* 2 -> ES */
    { "NOTICIAS", "PRONTO", "PRÓXIMAMENTE", "Próximamente", "¡Próximamente en NextPort Store!",
      "Enviar informe de error", "Enviando informe...",
      "Usar solo si el juego falló o no inicia (envía log + FW de PS5)",
      "Reparar juego (Restablecer Prefix y caché — Sin borrar partidas)",
      "Borra caché de shaders, logs y registro Wine manteniendo las partidas",
      "Activar modo DXVK seguro (Compatibilidad)",
      "Crea dxvk.conf ligero (2 hilos, async) para corregir cierres al iniciar",
      "Enviar log DL", "Enviando...",
      "Inicia el juego una vez primero para generar un log", "Enviando informe de error...",
      "Favoritos", "Favorito", "Quitar fav.", "UPDATE",
      "Add-ons", "Instalar", "Eliminar" },
    /* 3 -> FR */
    { "ACTU", "BIENTÔT", "BIENTÔT", "Bientôt", "Bientôt disponible sur NextPort Store !",
      "Envoyer un rapport de crash", "Envoi du rapport...",
      "Uniquement si le jeu plante ou ne se lance pas (envoie le log + FW PS5)",
      "Réparer le jeu (Réinitialiser Prefix & Cache — Garder sauvegardes)",
      "Efface le cache shaders, les logs et Wine tout en gardant vos sauvegardes",
      "Activer le mode DXVK sûr (Compatibilité)",
      "Crée un dxvk.conf léger (2 threads, async) pour corriger les plantages",
      "Envoyer log DL", "Envoi...",
      "Lancez le jeu une première fois pour générer un log", "Envoi du rapport de crash...",
      "Favoris", "Favori", "Retirer fav.", "MÀJ",
      "Add-ons", "Installer", "Supprimer" },
    /* 4 -> IT */
    { "NOVITÀ", "PRESTO", "IN ARRIVO", "In arrivo", "In arrivo su NextPort Store!",
      "Invia report crash", "Invio report...",
      "Usa solo se il gioco va in crash o non si avvia (invia log + FW PS5)",
      "Ripara gioco (Reset Prefix e Cache — Mantieni salvataggi)",
      "Pulisce cache shader, log e registro Wine mantenendo i salvataggi intatti",
      "Attiva modalità DXVK sicura (Compatibilità)",
      "Scrive dxvk.conf leggero (2 thread, async) per risolvere i crash all'avvio",
      "Invia log DL", "Invio...",
      "Avvia prima il gioco una volta per generare un log", "Invio report crash...",
      "Preferiti", "Preferito", "Rimuovi pref.", "UPDATE",
      "Add-on", "Installa", "Rimuovi" },
    /* 5 -> NL */
    { "NIEUWS", "BINNENKORT", "BINNENKORT", "Binnenkort", "Binnenkort in NextPort Store!",
      "Crashrapport verzenden", "Verzenden...",
      "Alleen gebruiken als het spel crasht of niet start (stuurt log + PS5 FW)",
      "Spel repareren (Reset Prefix & Cache — Behoud saves)",
      "Wist shadercache, logs en Wine-register terwijl saves behouden blijven",
      "Veilige DXVK-modus inschakelen (Compatibiliteit)",
      "Schrijft lichte dxvk.conf (2 threads, async) tegen opstartcrashes",
      "DL-log sturen", "Verzenden...",
      "Start het spel eerst één keer om een log te maken", "Crashrapport verzenden...",
      "Favorieten", "Favoriet", "Verwijderen", "UPDATE",
      "Add-ons", "Installeren", "Verwijderen" },
    /* 6 -> PL */
    { "NEWSY", "WKRÓTCE", "WKRÓTCE", "Wkrótce", "Wkrótce w NextPort Store!",
      "Wyślij raport błędu", "Wysyłanie raportu...",
      "Użyj tylko gdy gra się zawiesza lub nie uruchamia (wysyła log + PS5 FW)",
      "Napraw grę (Reset Prefix i Cache — Zachowaj zapisy)",
      "Czyści cache shaderów, logi i rejestr Wine z zachowaniem zapisów",
      "Włącz bezpieczny tryb DXVK (Zgodność)",
      "Tworzy lekki dxvk.conf (2 wątki, async), aby naprawić błędy startu",
      "Wyślij log DL", "Wysyłanie...",
      "Uruchom najpierw grę raz, aby wygenerować log", "Wysyłanie raportu błędu...",
      "Ulubione", "Ulubione", "Usuń z ulub.", "UPDATE",
      "Dodatki", "Zainstaluj", "Usuń" },
    /* 7 -> PT-BR */
    { "NOVIDADES", "EM BREVE", "EM BREVE", "Em breve", "Em breve na NextPort Store!",
      "Enviar relatório de erro", "Enviando relatório...",
      "Use apenas se o jogo travou ou não abre (envia log + FW do PS5)",
      "Reparar jogo (Resetar Prefix e Cache — Manter saves)",
      "Limpa cache de shaders, logs e registro Wine mantendo todos os saves",
      "Ativar modo DXVK seguro (Compatibilidade)",
      "Grava dxvk.conf leve (2 threads, async) para corrigir falhas ao iniciar",
      "Enviar log DL", "Enviando...",
      "Inicie o jogo uma vez primeiro para gerar um log", "Enviando relatório de erro...",
      "Favoritos", "Favorito", "Remover fav.", "UPDATE",
      "Add-ons", "Instalar", "Remover" },
    /* 8 -> PT-PT */
    { "NOVIDADES", "BREVE", "EM BREVE", "Em breve", "Em breve na NextPort Store!",
      "Enviar relatório de erro", "A enviar relatório...",
      "Use apenas se o jogo falhar ou não iniciar (envia registo + FW PS5)",
      "Reparar jogo (Repor Prefix e Cache — Manter gravações)",
      "Limpa cache de shaders, registos e Wine mantendo as gravações intactas",
      "Ativar modo DXVK seguro (Compatibilidade)",
      "Cria dxvk.conf leve (2 threads, async) para corrigir falhas no arranque",
      "Enviar log DL", "A enviar...",
      "Inicie o jogo uma vez primeiro para gerar um registo", "A enviar relatório...",
      "Favoritos", "Favorito", "Remover fav.", "UPDATE",
      "Add-ons", "Instalar", "Remover" },
    /* 9 -> RU */
    { "НОВОСТИ", "СКОРО", "СКОРО", "Скоро", "Скоро в NextPort Store!",
      "Отправить отчёт о сбое", "Отправка отчёта...",
      "Только если игра вылетает или не запускается (лог + прошивка PS5)",
      "Починить игру (Сброс Prefix и кэша — Сейвы целы)",
      "Очищает кэш шейдеров, логи и реестр Wine без удаления сохранений",
      "Включить безопасный DXVK (Совместимость)",
      "Создаёт лёгкий dxvk.conf (2 потока, async) от вылетов при запуске",
      "Отправить лог", "Отправка...",
      "Сначала запустите игру один раз для создания лога", "Отправка отчёта о сбое...",
      "Избранное", "В избранное", "Убрать из избр.", "ОБНОВЛ.",
      "Аддоны", "Установить", "Удалить" },
    /* 10 -> TR */
    { "HABERLER", "YAKINDA", "YAKINDA", "Yakında", "Yakında NextPort Store'da!",
      "Çökme Raporu Gönder", "Rapor Gönderiliyor...",
      "Yalnızca oyun çökerse veya açılmazsa kullanın (log + PS5 FW gönderir)",
      "Oyunu Onar (Prefix ve Önbellek Sıfırla — Kayıtlar Kalır)",
      "Shader önbelleğini, logları ve Wine ayarlarını sıfırlar, kayıtları korur",
      "Güvenli DXVK Modunu Aç (Uyumluluk)",
      "Başlangıç çökmelerini çözmek için hafif dxvk.conf (2 iş parçacığı) yazar",
      "DL Log Gönder", "Gönderiliyor...",
      "Log oluşturmak için önce oyunu bir kez başlatın", "Çökme raporu gönderiliyor...",
      "Favoriler", "Favori", "Favoriden Çıkar", "GÜNCELLE",
      "Eklentiler", "Kur", "Kaldır" },
    /* 11 -> AR */
    { "أخبار", "قريباً", "قريباً", "قريباً", "قريباً في متجر NextPort!",
      "إرسال تقرير عطل", "جاري إرسال التقرير...",
      "استخدمه فقط إذا تعطلت اللعبة أو لم تقلع (يرسل اللوق + إصدار PS5)",
      "إصلاح اللعبة (تصفير الكاش والبيئة مع حفظ التخزينات)",
      "يمسح كاش الشيدر والسجلات وإعدادات Wine مع الحفاظ على التخزينات سليمة",
      "تفعيل وضع DXVK الآمن (حل مشاكل التوافق)",
      "ينشئ ملف dxvk.conf خفيفاً لحل مشاكل الإقلاع على إصدارات النظام",
      "إرسال لوق التحميل", "جاري الإرسال...",
      "شغّل اللعبة مرة واحدة أولاً لتوليد ملف اللوق", "جاري إرسال تقرير العطل...",
      "المفضلة", "إضافة للمفضلة", "إزالة من المفضلة", "تحديث",
      "الإضافات", "تثبيت", "إزالة" },
    /* 12 -> FA */
    { "اخبار", "به‌زودی", "به‌زودی", "به‌زودی", "به‌زودی در NextPort Store!",
      "ارسال گزارش خطا", "در حال ارسال گزارش...",
      "فقط در صورت کرش یا اجرا نشدن بازی استفاده کنید (لاگ + نسخه PS5)",
      "تعمیر بازی (ریست کش و Prefix — حفظ سیوها)",
      "کش شیدر، لاگ‌ها و تنظیمات Wine را پاک می‌کند و سیوها دست‌نخورده می‌مانند",
      "فعال‌سازی حالت امن DXVK (رفع خطای اجرا)",
      "فایل سبک dxvk.conf برای رفع کرش هنگام اجرا ایجاد می‌کند",
      "ارسال لاگ دانلود", "در حال ارسال...",
      "ابتدا بازی را یک بار اجرا کنید تا لاگ ساخته شود", "در حال ارسال گزارش خطا...",
      "علاقه‌مندی‌ها", "افزودن به علاقه‌مندی", "حذف علاقه‌مندی", "آپدیت",
      "افزونه‌ها", "نصب", "حذف" },
    /* 13 -> ID */
    { "BERITA", "SEGERA", "SEGERA HADIR", "Segera Hadir", "Segera hadir di NextPort Store!",
      "Kirim Laporan Crash", "Mengirim Laporan...",
      "Gunakan hanya jika game crash atau gagal dibuka (kirim log + FW PS5)",
      "Perbaiki Game (Reset Prefix & Cache — Simpan Save)",
      "Menghapus cache shader, log & Wine tanpa menghapus file save",
      "Aktifkan Mode DXVK Aman (Kompatibilitas)",
      "Menulis dxvk.conf ringan (2 thread, async) untuk mengatasi crash awal",
      "Kirim Log DL", "Mengirim...",
      "Jalankan game sekali terlebih dahulu untuk membuat log", "Mengirim laporan crash...",
      "Favorit", "Favorit", "Hapus Favorit", "UPDATE",
      "Add-ons", "Pasang", "Hapus" },
    /* 14 -> UR */
    { "خبریں", "جلد", "جلد آ رہا ہے", "جلد آ رہا ہے", "جلد NextPort Store میں دستیاب ہوگا!",
      "کریش رپورٹ بھیجیں", "رپورٹ بھیجی جا رہی ہے...",
      "صرف تب استعمال کریں جب گیم کریش ہو یا نہ چلے (لاگ + PS5 FW)",
      "گیم مرمت کریں (کیش ری سیٹ — سیو محفوظ)",
      "شیڈر کیش، لاگز اور Wine ری سیٹ کرتا ہے اور سیو محفوظ رکھتا ہے",
      "محفوظ DXVK موڈ فعال کریں (مطابقت)",
      "شروع میں کریش حل کرنے کے لیے ہلکا dxvk.conf بناتا ہے",
      "DL لاگ بھیجیں", "بھیجا جا رہا ہے...",
      "لاگ بنانے کے لیے پہلے گیم کو ایک بار چلائیں", "کریش رپورٹ بھیجی جا رہی ہے...",
      "پسندیدہ", "پسندیدہ", "ہٹائیں", "اپ ڈیٹ",
      "ایڈ آنز", "انسٹال", "ہٹائیں" }
};

static inline const NpLangV6 *np_lang_v6_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_v6[idx];
}

typedef struct {
    const char *err_no_space;      /* "%s", need_gb, free_gb */
    const char *opt_verify;
    const char *opt_verify_update;
    const char *opt_verify_sub;
    const char *opt_verify_upd_sub;
    const char *toast_verified;    /* ver */
    const char *status_healthy;    /* installed_ver, latest_ver */
    const char *status_upd_avail;  /* installed_ver, latest_ver */
} NpLangV7;

static const NpLangV7 k_lang_v7[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    { "Not enough %s space! Need %.1f GB (%.1f GB free)",
      "Verify Install & Quick Fix", "Verify & Install Missing Update",
      "Checks installed version & clears DXVK shader cache for smoother boot",
      "Installs the latest FW/stability update for this game via PS5 BGFT",
      "Verified OK (%s) — Shader cache cleaned!",
      "Status: Healthy (%s)  •  Up to date (v%s)",
      "Status: Installed %s  •  Update v%s available!" },
    /* 1 -> DE */
    { "Nicht genug %s-Speicher! Benötigt %.1f GB (%.1f GB frei)",
      "Installation prüfen & Schnellreparatur", "Prüfen & fehlendes Update installieren",
      "Prüft die installierte Version und leert den DXVK-Shader-Cache",
      "Installiert das neueste FW-/Stabilitäts-Update über PS5 BGFT",
      "Prüfung OK (%s) — Shader-Cache geleert!",
      "Status: Gesund (%s)  •  Aktuell (v%s)",
      "Status: Installiert %s  •  Update v%s verfügbar!" },
    /* 2 -> ES */
    { "¡Sin espacio %s suficiente! Necesita %.1f GB (%.1f GB libres)",
      "Verificar instalación y arreglo rápido", "Verificar e instalar actualización",
      "Comprueba la versión instalada y limpia la caché de shaders DXVK",
      "Instala la última actualización de FW y estabilidad por PS5 BGFT",
      "Verificado OK (%s) — ¡Caché de shaders limpiada!",
      "Estado: Correcto (%s)  •  Actualizado (v%s)",
      "Estado: Instalado %s  •  ¡Actualización v%s disponible!" },
    /* 3 -> FR */
    { "Espace %s insuffisant ! Requis %.1f Go (%.1f Go libres)",
      "Vérifier l'installation et correctif rapide", "Vérifier et installer la MÀJ",
      "Vérifie la version installée et vide le cache shaders DXVK",
      "Installe la dernière mise à jour FW/stabilité via PS5 BGFT",
      "Vérifié OK (%s) — Cache shaders nettoyé !",
      "État : Sain (%s)  •  À jour (v%s)",
      "État : Installé %s  •  MÀJ v%s disponible !" },
    /* 4 -> IT */
    { "Spazio %s insufficiente! Richiesti %.1f GB (%.1f GB liberi)",
      "Verifica installazione e fix rapido", "Verifica e installa aggiornamento",
      "Controlla la versione installata e pulisce la cache shader DXVK",
      "Installa l'ultimo aggiornamento FW/stabilità tramite PS5 BGFT",
      "Verificato OK (%s) — Cache shader pulita!",
      "Stato: Sano (%s)  •  Aggiornato (v%s)",
      "Stato: Installato %s  •  Aggiornamento v%s disponibile!" },
    /* 5 -> NL */
    { "Onvoldoende %s-ruimte! Nodig %.1f GB (%.1f GB vrij)",
      "Installatie controleren & snelle fix", "Controleren & update installeren",
      "Controleert de versie en wist de DXVK-shadercache voor betere start",
      "Installeert de nieuwste FW-/stabiliteitsupdate via PS5 BGFT",
      "Gecontroleerd OK (%s) — Shadercache gewist!",
      "Status: Gezond (%s)  •  Actueel (v%s)",
      "Status: Geïnstalleerd %s  •  Update v%s beschikbaar!" },
    /* 6 -> PL */
    { "Za mało miejsca (%s)! Wymagane %.1f GB (%.1f GB wolne)",
      "Sprawdź instalację i szybka naprawa", "Sprawdź i zainstaluj aktualizację",
      "Sprawdza wersję i czyści pamięć podręczną shaderów DXVK",
      "Instaluje najnowszą aktualizację FW/stabilności przez PS5 BGFT",
      "Sprawdzono OK (%s) — Cache shaderów wyczyszczony!",
      "Status: OK (%s)  •  Aktualna (v%s)",
      "Status: Zainstalowano %s  •  Dostępna aktualizacja v%s!" },
    /* 7 -> PT-BR */
    { "Espaço %s insuficiente! Precisa %.1f GB (%.1f GB livres)",
      "Verificar instalação e correção rápida", "Verificar e instalar atualização",
      "Verifica a versão instalada e limpa o cache de shaders DXVK",
      "Instala a atualização mais recente de FW/estabilidade via PS5 BGFT",
      "Verificado OK (%s) — Cache de shaders limpo!",
      "Status: Saudável (%s)  •  Atualizado (v%s)",
      "Status: Instalado %s  •  Atualização v%s disponível!" },
    /* 8 -> PT-PT */
    { "Espaço %s insuficiente! Necessita %.1f GB (%.1f GB livres)",
      "Verificar instalação e correção rápida", "Verificar e instalar atualização",
      "Verifica a versão instalada e limpa a cache de shaders DXVK",
      "Instala a atualização mais recente de FW/estabilidade via PS5 BGFT",
      "Verificado OK (%s) — Cache de shaders limpa!",
      "Estado: Saudável (%s)  •  Atualizado (v%s)",
      "Estado: Instalado %s  •  Atualização v%s disponível!" },
    /* 9 -> RU */
    { "Недостаточно места (%s)! Нужно %.1f ГБ (свободно %.1f ГБ)",
      "Проверить установку и быстрый фикс", "Проверить и установить обновление",
      "Проверяет версию и очищает кэш шейдеров DXVK для плавного запуска",
      "Устанавливает последнее обновление FW/стабильности через PS5 BGFT",
      "Проверка OK (%s) — Кэш шейдеров очищен!",
      "Статус: В порядке (%s)  •  Актуально (v%s)",
      "Статус: Установлено %s  •  Доступно обновление v%s!" },
    /* 10 -> TR */
    { "Yetersiz %s alanı! Gereken %.1f GB (%.1f GB boş)",
      "Kurulumu Doğrula ve Hızlı Onarım", "Doğrula ve Eksik Güncellemeyi Kur",
      "Kurulu sürümü kontrol eder ve DXVK shader önbelleğini temizler",
      "PS5 BGFT üzerinden en son FW/kararlılık güncellemesini kurar",
      "Doğrulandı OK (%s) — Shader önbelleği temizlendi!",
      "Durum: Sağlıklı (%s)  •  Güncel (v%s)",
      "Durum: Kurulu %s  •  v%s güncellemesi mevcut!" },
    /* 11 -> AR */
    { "المساحة غير كافية (%s)! تحتاج %.1f GB (المتاح %.1f GB)",
      "فحص التثبيت وإصلاح سريع", "فحص وتثبيت التحديث الناقص",
      "يتحقق من الإصدار المثبّت وينظف كاش شيدر DXVK لإقلاع أسرع",
      "يثبّت أحدث تحديث للتوافق والاستقرار عبر PS5 BGFT",
      "الفحص سليم (%s) — تم تنظيف كاش الشيدر!",
      "الحالة: سليم (%s)  •  محدّث (v%s)",
      "الحالة: مثبّت %s  •  يتوفر تحديث v%s!" },
    /* 12 -> FA */
    { "فضای %s کافی نیست! نیاز به %.1f GB (آزاد %.1f GB)",
      "بررسی نصب و رفع سریع خطا", "بررسی و نصب آپدیت جدید",
      "نسخه نصب‌شده را بررسی و کش شیدر DXVK را پاک می‌کند",
      "جدیدترین آپدیت سازگاری و پایداری را از طریق PS5 BGFT نصب می‌کند",
      "بررسی موفق (%s) — کش شیدر پاک شد!",
      "وضعیت: سالم (%s)  •  به‌روز (v%s)",
      "وضعیت: نصب‌شده %s  •  آپدیت v%s موجود است!" },
    /* 13 -> ID */
    { "Ruang %s tidak cukup! Butuh %.1f GB (%.1f GB tersisa)",
      "Verifikasi Instalasi & Perbaikan Cepat", "Verifikasi & Pasang Pembaruan",
      "Memeriksa versi terpasang & membersihkan cache shader DXVK",
      "Memasang pembaruan FW/stabilitas terbaru melalui PS5 BGFT",
      "Terverifikasi OK (%s) — Cache shader dibersihkan!",
      "Status: Sehat (%s)  •  Terbaru (v%s)",
      "Status: Terpasang %s  •  Pembaruan v%s tersedia!" },
    /* 14 -> UR */
    { "%s میں جگہ ناکافی ہے! %.1f GB درکار (%.1f GB خالی)",
      "انسٹالیشن جانچ اور فوری مرمت", "جانچ اور تازہ اپ ڈیٹ انسٹال کریں",
      "انسٹال ورژن جانچتا ہے اور DXVK شیڈر کیش صاف کرتا ہے",
      "PS5 BGFT کے ذریعے تازہ ترین FW/استحکام اپ ڈیٹ انسٹال کرتا ہے",
      "جانچ درست (%s) — شیڈر کیش صاف ہو گیا!",
      "حالت: درست (%s)  •  تازہ ترین (v%s)",
      "حالت: انسٹال %s  •  اپ ڈیٹ v%s دستیاب ہے!" }
};

static inline const NpLangV7 *np_lang_v7_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_v7[idx];
}

typedef struct {
    bool        is_rtl;
    const char *badge;
    const char *p1;
    const char *p2;
    const char *p2b; /* Optional 2nd explicit line for RTL right-alignment */
    const char *p3;
    const char *p3b; /* Optional 2nd explicit line for RTL right-alignment */
    const char *quote;
    const char *thanks;
    const char *btn_continue;
    const char *btn_support;
    const char *btn_hide;
} NpLangDevNote;

static const NpLangDevNote k_lang_dev_note[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    { false,
      "★  A NOTE FROM THE DEVELOPER (youss17x)  ★",
      "Running NextPort Store and developing PS5 ports carries real ongoing costs — high-speed servers, storage, and continuous development.",
      "The games in this store are not ready-made copies — every single port takes massive effort and time to bring the full game natively to PS5 with full DualSense support, custom fixes, and add-ons delivered in a single click.",
      NULL,
      "I will keep bringing many more PS5 ports! NextPort stays 100% FREE for everyone — optional VIP support (€5/mo) unlocks Ultra-Fast Downloads, Early Access & Game Polls.",
      NULL,
      "\"Love for your brother what you love for yourself.\"",
      "Thank you for your understanding and support — enjoy your time!",
      "Continue to Store", "Support on Ko-fi (€5/mo)", "Don't show again" },
    /* 1 -> DE */
    { false,
      "★  HINWEIS VOM ENTWICKLER (youss17x)  ★",
      "Der Betrieb von NextPort Store und die Entwicklung von PS5-Ports verursachen echte laufende Kosten — schnelle Server, Speicher und ständige Weiterentwicklung.",
      "Die Spiele hier sind keine fertigen Kopien — jeder Port kostet viel Mühe und Zeit, um das komplette Spiel nativ mit DualSense-Support, Fixes und Add-ons per einem Klick auf die PS5 zu bringen.",
      NULL,
      "Ich werde noch viele weitere PS5-Ports bringen! NextPort bleibt für alle 100% KOSTENLOS — optionaler VIP-Support (€5/Monat) bietet ultraschnelle Downloads, Early Access & Umfragen.",
      NULL,
      "„Wünsche deinem Bruder, was du dir selbst wünschst.“",
      "Vielen Dank für euer Verständnis und eure Unterstützung — viel Spaß!",
      "Zum Store", "Auf Ko-fi unterstützen (€5)", "Nicht mehr anzeigen" },
    /* 2 -> ES */
    { false,
      "★  NOTA DEL DESARROLLADOR (youss17x)  ★",
      "Mantener NextPort Store y desarrollar ports para PS5 conlleva gastos reales y constantes: servidores rápidos, almacenamiento y desarrollo continuo.",
      "Los juegos de esta tienda no vienen hechos — cada port requiere mucho esfuerzo y tiempo para llevar el juego completo de forma nativa a PS5 con soporte DualSense, mejoras y extras en un solo clic.",
      NULL,
      "¡Seguiré trayendo muchos más juegos a PS5! NextPort sigue siendo 100% GRATIS para todos — el soporte VIP opcional (€5/mes) desbloquea descargas ultrarrápidas, acceso anticipado y votaciones.",
      NULL,
      "«Ama para tu hermano lo que amas para ti mismo.»",
      "¡Gracias por vuestra comprensión y apoyo — disfrutad del juego!",
      "Ir a la tienda", "Apoyar en Ko-fi (€5/mes)", "No volver a mostrar" },
    /* 3 -> FR */
    { false,
      "★  MESSAGE DU DÉVELOPPEUR (youss17x)  ★",
      "Faire tourner NextPort Store et développer des ports PS5 représente de vrais coûts continus : serveurs rapides, stockage et développement permanent.",
      "Les jeux ici ne sont pas prêts à l'emploi — chaque port demande énormément d'efforts et de temps pour offrir le jeu complet sur PS5 avec support DualSense, correctifs et add-ons en un seul clic.",
      NULL,
      "Je continuerai à sortir plein d'autres jeux sur PS5 ! NextPort reste 100% GRATUIT pour tous — le soutien VIP optionnel (5 €/mois) débloque les téléchargements ultra-rapides, l'accès anticipé et les votes.",
      NULL,
      "« Aime pour ton frère ce que tu aimes pour toi-même. »",
      "Merci pour votre compréhension et votre soutien — amusez-vous bien !",
      "Continuer", "Soutenir sur Ko-fi (5 €/mois)", "Ne plus afficher" },
    /* 4 -> IT */
    { false,
      "★  NOTA DELLO SVILUPPATORE (youss17x)  ★",
      "Gestire NextPort Store e sviluppare port per PS5 comporta costi reali e continui: server veloci, spazio di archiviazione e sviluppo costante.",
      "I giochi in questo store non sono già pronti — ogni port richiede grande impegno e tempo per portare il gioco completo su PS5 con supporto DualSense, fix e add-on in un solo clic.",
      NULL,
      "Continuerò a portare tantissimi altri giochi su PS5! NextPort resta 100% GRATIS per tutti — il supporto VIP opzionale (€5/mese) sblocca download ultraveloci, accesso anticipato e sondaggi.",
      NULL,
      "«Ama per tuo fratello ciò che ami per te stesso.»",
      "Grazie per la comprensione e il supporto — buon divertimento!",
      "Vai allo Store", "Supporta su Ko-fi (€5/mese)", "Non mostrare più" },
    /* 5 -> NL */
    { false,
      "★  BERICHT VAN DE ONTWIKKELAAR (youss17x)  ★",
      "Het draaien van NextPort Store en bouwen van PS5-ports brengt echte maandelijkse kosten met zich mee: snelle servers, opslag en doorlopende ontwikkeling.",
      "De games hier zijn geen kant-en-klare bestanden — elke port kost enorm veel tijd en werk om het volledige spel met DualSense-ondersteuning, fixes en add-ons in één klik op PS5 te bieden.",
      NULL,
      "Ik blijf nog veel meer PS5-ports uitbrengen! NextPort blijft 100% GRATIS voor iedereen — optionele VIP-steun (€5/mnd) geeft ultrasnelle downloads, vroege toegang en stemrecht.",
      NULL,
      "\"Gun je broeder wat je jezelf gunt.\"",
      "Bedankt voor jullie begrip en steun — veel speelplezier!",
      "Naar de Store", "Steun op Ko-fi (€5/mnd)", "Niet meer tonen" },
    /* 6 -> PL */
    { false,
      "★  WIADOMOŚĆ OD TWÓRCY (youss17x)  ★",
      "Utrzymanie NextPort Store i tworzenie portów na PS5 wiąże się ze stałymi kosztami: szybkie serwery, przestrzeń dyskowa i ciągły rozwój.",
      "Gry w tym sklepie nie są gotowcami — każdy port wymaga ogromu pracy i czasu, aby dostarczyć pełną grę na PS5 z obsługą DualSense, poprawkami i dodatkami jednym kliknięciem.",
      NULL,
      "Będę dodawać jeszcze więcej gier na PS5! NextPort pozostaje w 100% DARMOWY dla wszystkich — opcjonalne wsparcie VIP (€5/mies.) daje ultraszybkie pobieranie, wczesny dostęp i ankiety.",
      NULL,
      "„Życz swojemu bratu tego, czego życzysz sobie.”",
      "Dziękuję za wyrozumiałość i wsparcie — miłej zabawy!",
      "Przejdź do sklepu", "Wesprzyj na Ko-fi (€5)", "Nie pokazuj więcej" },
    /* 7 -> PT-PT */
    { false,
      "★  NOTA DO PROGRAMADOR (youss17x)  ★",
      "Manter a NextPort Store e desenvolver ports para PS5 tem custos reais e contínuos: servidores rápidos, armazenamento e desenvolvimento constante.",
      "Os jogos nesta loja não vêm prontos — cada port exige muito esforço e tempo para trazer o jogo completo para a PS5 com suporte DualSense, correções e extras num só clique.",
      NULL,
      "Vou continuar a trazer muitos mais jogos para a PS5! A NextPort continua 100% GRÁTIS para todos — o apoio VIP opcional (€5/mês) desbloqueia downloads ultrarrápidos, acesso antecipado e votações.",
      NULL,
      "«Ama para o teu irmão o que amas para ti mesmo.»",
      "Obrigado pela compreensão e apoio — diverte-te!",
      "Ir para a Loja", "Apoiar no Ko-fi (€5/mês)", "Não mostrar novamente" },
    /* 8 -> PT-BR */
    { false,
      "★  MENSAGEM DO DESENVOLVEDOR (youss17x)  ★",
      "Manter a NextPort Store e desenvolver ports para PS5 gera custos reais todo mês: servidores rápidos, armazenamento e desenvolvimento contínuo.",
      "Os jogos aqui não vêm prontos — cada port exige muito esforço e tempo para entregar o jogo completo no PS5 com suporte DualSense, correções e add-ons em apenas um clique.",
      NULL,
      "Vou continuar trazendo muitos outros jogos para o PS5! A NextPort continua 100% GRÁTIS para todos — o apoio VIP opcional (€5/mês) libera downloads ultrarrápidos, acesso antecipado e enquetes.",
      NULL,
      "\"Ame para o seu irmão o que você ama para si mesmo.\"",
      "Obrigado pela compreensão e apoio — bom divertimento!",
      "Continuar", "Apoiar no Ko-fi (€5/mês)", "Não mostrar novamente" },
    /* 9 -> RU */
    { false,
      "★  СООБЩЕНИЕ ОТ РАЗРАБОТЧИКА (youss17x)  ★",
      "Поддержка NextPort Store и разработка портов для PS5 требуют постоянных затрат: быстрые серверы, хранилище и непрерывная работа.",
      "Игры здесь не готовые — каждый порт требует огромного труда и времени, чтобы полноценно перенести игру на PS5 с поддержкой DualSense, исправлениями и дополнениями в один клик.",
      NULL,
      "Я продолжу выпускать ещё больше игр на PS5! NextPort остаётся на 100% БЕСПЛАТНЫМ для всех — добровольная VIP-поддержка (€5/мес) открывает максимальную скорость, ранний доступ и голосования.",
      NULL,
      "«Желай своему брату того же, чего желаешь себе.»",
      "Спасибо за понимание и поддержку — приятной игры!",
      "В магазин", "Поддержать на Ko-fi (€5)", "Больше не показывать" },
    /* 10 -> TR */
    { false,
      "★  GELİŞTİRİCİDEN NOT (youss17x)  ★",
      "NextPort Store'u çalıştırmak ve PS5 portları geliştirmek sürekli maliyet gerektiriyor: yüksek hızlı sunucular, depolama ve aralıksız geliştirme.",
      "Bu mağazadaki oyunlar hazır değil — her bir portu DualSense desteği, özel düzeltmeler ve eklentilerle tek tıkla PS5'e getirmek büyük emek ve zaman alıyor.",
      NULL,
      "PS5'e daha pek çok oyun getirmeye devam edeceğim! NextPort herkes için %100 ÜCRETSİZ kalacak — isteğe bağlı VIP destek (€5/ay) ultra hızlı indirme, erken erişim ve oylamaları açar.",
      NULL,
      "\"Kendin için sevdiğini kardeşin için de sev.\"",
      "Anlayışınız ve desteğiniz için teşekkürler — iyi eğlenceler!",
      "Mağazaya Geç", "Ko-fi'de Destekle (€5/ay)", "Bir daha gösterme" },
    /* 11 -> AR */
    { true,
      "★  رسالة من مطور NextPort (youss17x)  ★",
      "مشروع NextPort Store وتطوير بورتات PS5 يكلفني الكثير من السيرفرات والتخزين والتطوير المستمر.",
      "الألعاب الموجودة هنا ليست ألعاباً جاهزة — بل أبذل فيها جهداً ووقتاً لنقل كل لعبة كاملة",
      "كنسخة أصلية على PS5، بدعم كامل للتحكم والتعديلات والإضافات تصلك بضغطة زر واحدة فقط.",
      "سأستمر بتقديم الكثير من الألعاب الكلاسيكية والحديثة باستمرار — المتجر مجاني 100% للجميع،",
      "والدعم الاختياري (€5/شهر) يفتح التحميل فائق السرعة، الوصول المبكر، والتصويت للعبة القادمة.",
      "« أحب لأخيك ما تحب لنفسك »",
      "شكراً لكم على تفهمكم ودعمكم، وأتمنى لكم الاستمتاع بوقتكم!",
      "متابعة إلى المتجر", "ادعم المشروع (Ko-fi)", "عدم الإظهار مجدداً" },
    /* 12 -> FA */
    { true,
      "★  پیامی از توسعه‌دهنده NextPort (youss17x)  ★",
      "نگهداری NextPort Store و ساخت پورت‌های PS5 هزینه واقعی سرور، فضای ذخیره‌سازی و توسعه مداوم دارد.",
      "بازی‌های این فروشگاه آماده نیستند — برای انتقال کامل هر بازی به PS5 زمان و تلاش زیادی صرف می‌شود",
      "با پشتیبانی کامل DualSense، بهینه‌سازی‌ها و افزونه‌ها که فقط با یک کلیک در اختیار شماست.",
      "من به عرضه بازی‌های بیشتر برای PS5 ادامه می‌دهم — فروشگاه برای همه ۱۰۰٪ رایگان می‌ماند،",
      "و حمایت اختیاری VIP (€5/ماه) دانلود فوق‌سریع، دسترسی زودهنگام و رأی‌گیری بازی بعدی را باز می‌کند.",
      "« برای برادرت همان را بخواه که برای خودت می‌خواهی »",
      "از درک و حمایت شما سپاسگزارم — از بازی لذت ببرید!",
      "ورود به فروشگاه", "حمایت در Ko-fi (€5)", "دیگر نشان نده" },
    /* 13 -> ID */
    { false,
      "★  PESAN DARI PENGEMBANG (youss17x)  ★",
      "Menjalankan NextPort Store dan mengembangkan port PS5 membutuhkan biaya nyata setiap bulan: server cepat, penyimpanan, dan pengembangan berkelanjutan.",
      "Game di toko ini bukan salinan jadi — setiap port membutuhkan kerja keras dan waktu besar agar berjalan penuh di PS5 dengan dukungan DualSense, perbaikan, dan add-on hanya dalam satu klik.",
      NULL,
      "Saya akan terus menghadirkan banyak game baru untuk PS5! NextPort tetap 100% GRATIS untuk semua — dukungan VIP opsional (€5/bln) membuka unduhan super cepat, akses awal & polling game.",
      NULL,
      "\"Cintailah saudaramu sebagaimana kamu mencintai dirimu sendiri.\"",
      "Terima kasih atas pengertian dan dukungannya — selamat bermain!",
      "Lanjut ke Toko", "Dukung di Ko-fi (€5/bln)", "Jangan tampilkan lagi" },
    /* 14 -> UR */
    { true,
      "★  ڈیولپر کا پیغام — NextPort (youss17x)  ★",
      "NextPort Store اور PS5 پورٹس چلانے پر تیز سرورز، اسٹوریج اور مسلسل محنت کے حقیقی اخراجات آتے ہیں۔",
      "یہاں موجود گیمز بنی بنائی نہیں ہوتیں — ہر گیم کو مکمل طور پر PS5 پر لانے میں بہت محنت اور وقت لگتا ہے",
      "مکمل DualSense سپورٹ، اصلاحات اور ایڈ آنز کے ساتھ جو آپ کو صرف ایک کلک میں ملتے ہیں۔",
      "میں مزید بہت سی PS5 گیمز لاتا رہوں گا — یہ اسٹور سب کے لیے 100% مفت رہے گا،",
      "اور اختیاری VIP سپورٹ (€5/ماہ) تیز ترین ڈاؤن لوڈ، ارلی ایکسیس اور ووٹنگ ان لاک کرتا ہے۔",
      "« اپنے بھائی کے لیے وہی پسند کرو جو اپنے لیے پسند کرتے ہو »",
      "آپ کی سمجھ اور سپورٹ کا شکریہ — اپنا وقت خوب انجوائے کریں!",
      "اسٹور میں جائیں", "Ko-fi پر سپورٹ (€5)", "دوبارہ نہ دکھائیں" }
};

static inline const NpLangDevNote *np_lang_dev_note_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_dev_note[idx];
}

typedef struct {
    const char *sup_desc;
    const char *kofi_hdr;
    const char *vip_tier_lbl;
    const char *vip_enter_btn;
    const char *kb_title;
    const char *kb_clear;
    const char *kb_verify;
    const char *kb_cancel;
    const char *toast_cleared;
    const char *toast_expired;
    const char *toast_dev_limit;
    const char *toast_invalid;
} NpLangVip;

static const NpLangVip k_lang_vip[NP_LANG_STR_COUNT] = {
    /* 0 -> EN */
    { "VIP (€5/mo): Ultra-Fast Priority Downloads, Early Access to new PS5 ports, Game Polls & Hall of Fame!",
      "Support on Ko-fi", "★ VIP Supporter  •  €5 / Month", "Enter VIP Email / Code",
      "★ VIP Access — Enter Ko-fi Email or NP-XXXXXX Code", "Clear", "Verify VIP", "Cancel",
      "VIP membership cleared", "VIP expired — renew on Ko-fi", "VIP already linked to another PS5 (1 max)", "Invalid Ko-fi email or VIP code" },
    /* 1 -> DE */
    { "VIP (€5/Monat): Ultraschnelle Downloads, Early Access für neue PS5-Ports, Umfragen & Hall of Fame!",
      "Auf Ko-fi unterstützen", "★ VIP-Unterstützer • €5 / Monat", "VIP E-Mail / Code",
      "★ VIP-Zugang — Ko-fi E-Mail oder NP-XXXXXX eingeben", "Leeren", "VIP prüfen", "Abbrechen",
      "VIP-Mitgliedschaft gelöscht", "VIP abgelaufen — auf Ko-fi erneuern", "VIP bereits mit einer anderen PS5 verknüpft (max. 1)", "Ungültige E-Mail oder VIP-Code" },
    /* 2 -> ES */
    { "VIP (€5/mes): ¡Descargas ultrarrápidas, acceso anticipado a nuevos ports de PS5, votaciones y Hall of Fame!",
      "Apoyar en Ko-fi", "★ Miembro VIP  •  €5 / Mes", "Introducir Email / Código VIP",
      "★ Acceso VIP — Introduce tu email de Ko-fi o código NP-XXXXXX", "Borrar", "Verificar VIP", "Cancelar",
      "Membresía VIP borrada", "VIP expirado — renueva en Ko-fi", "VIP ya vinculado a otra PS5 (máx. 1)", "Email de Ko-fi o código inválido" },
    /* 3 -> FR */
    { "VIP (5 €/mois) : Téléchargements ultra-rapides, accès anticipé aux nouveaux ports PS5, sondages & Hall of Fame !",
      "Soutenir sur Ko-fi", "★ Membre VIP  •  5 € / Mois", "Email Ko-fi / Code VIP",
      "★ Accès VIP — Entrez votre email Ko-fi ou code NP-XXXXXX", "Effacer", "Vérifier VIP", "Annuler",
      "Accès VIP effacé", "VIP expiré — renouvelez sur Ko-fi", "VIP déjà lié à une autre PS5 (1 max)", "Email Ko-fi ou code VIP invalide" },
    /* 4 -> IT */
    { "VIP (€5/mese): Download ultraveloci, accesso anticipato ai nuovi port PS5, sondaggi e Hall of Fame!",
      "Supporta su Ko-fi", "★ Supporter VIP • €5 / Mese", "Email Ko-fi / Codice VIP",
      "★ Accesso VIP — Inserisci email Ko-fi o codice NP-XXXXXX", "Pulisci", "Verifica VIP", "Annulla",
      "Abbonamento VIP rimosso", "VIP scaduto — rinnova su Ko-fi", "VIP già collegato a un'altra PS5 (max 1)", "Email Ko-fi o codice non valido" },
    /* 5 -> NL */
    { "VIP (€5/mnd): Ultrasnelle downloads, vroege toegang tot nieuwe PS5-ports, polls & Hall of Fame!",
      "Steun op Ko-fi", "★ VIP Supporter • €5 / Maand", "VIP E-mail / Code",
      "★ VIP Toegang — Voer Ko-fi e-mail of NP-XXXXXX code in", "Wissen", "VIP testen", "Annuleren",
      "VIP-lidmaatschap gewist", "VIP verlopen — verleng op Ko-fi", "VIP al gekoppeld aan een andere PS5 (max. 1)", "Ongeldige e-mail of VIP-code" },
    /* 6 -> PL */
    { "VIP (€5/mies.): Ultraszybkie pobieranie, wczesny dostęp do nowych portów PS5, ankiety i Hall of Fame!",
      "Wesprzyj na Ko-fi", "★ VIP Supporter • €5 / Mies.", "E-mail Ko-fi / Kod VIP",
      "★ Dostęp VIP — Wpisz e-mail Ko-fi lub kod NP-XXXXXX", "Wyczyść", "Sprawdź VIP", "Anuluj",
      "Usunięto członkostwo VIP", "VIP wygasł — odnów na Ko-fi", "VIP jest już przypisany do innej PS5 (maks. 1)", "Nieprawidłowy e-mail lub kod VIP" },
    /* 7 -> PT-PT */
    { "VIP (€5/mês): Downloads ultrarrápidos, acesso antecipado a novos ports PS5, votações e Hall of Fame!",
      "Apoiar no Ko-fi", "★ Apoiante VIP • €5 / Mês", "Email Ko-fi / Código VIP",
      "★ Acesso VIP — Introduza o email Ko-fi ou código NP-XXXXXX", "Limpar", "Verificar VIP", "Cancelar",
      "Acesso VIP removido", "VIP expirado — renove no Ko-fi", "VIP já associado a outra PS5 (máx. 1)", "Email Ko-fi ou código inválido" },
    /* 8 -> PT-BR */
    { "VIP (€5/mês): Downloads ultrarrápidos, acesso antecipado a novos ports PS5, enquetes e Hall of Fame!",
      "Apoiar no Ko-fi", "★ Apoiador VIP • €5 / Mês", "Email Ko-fi / Código VIP",
      "★ Acesso VIP — Digite seu email Ko-fi ou código NP-XXXXXX", "Limpar", "Verificar VIP", "Cancelar",
      "Assinatura VIP removida", "VIP expirado — renove no Ko-fi", "VIP já vinculado a outro PS5 (máx. 1)", "Email Ko-fi ou código inválido" },
    /* 9 -> RU */
    { "VIP (€5/мес): Максимальная скорость загрузки, ранний доступ к новым портам PS5, опросы и Зал славы!",
      "Поддержать на Ko-fi", "★ VIP-поддержка • €5 / Мес", "Email Ko-fi / Код VIP",
      "★ VIP-доступ — Введите email Ko-fi или код NP-XXXXXX", "Очистить", "Проверить", "Отмена",
      "VIP-подписка очищена", "VIP истёк — продлите на Ko-fi", "VIP уже привязан к другой PS5 (макс. 1)", "Неверный email или код VIP" },
    /* 10 -> TR */
    { "VIP (€5/ay): Ultra hızlı indirmeler, yeni PS5 portlarına erken erişim, anketler ve Onur Listesi!",
      "Ko-fi'de Destekle", "★ VIP Destekçi • €5 / Ay", "Ko-fi E-posta / VIP Kod",
      "★ VIP Erişim — Ko-fi E-postası veya NP-XXXXXX Kodu Girin", "Temizle", "VIP Doğrula", "İptal",
      "VIP üyeliği temizlendi", "VIP süresi doldu — Ko-fi'den yenileyin", "VIP başka bir PS5'e bağlı (en fazla 1)", "Geçersiz Ko-fi e-postası veya VIP kodu" },
    /* 11 -> AR */
    { "اشتراك VIP (€5/شهر): تحميل فائق السرعة، وصول مبكر للألعاب الجديدة، تصويت الألعاب، واسمك في لوحة الشرف!",
      "ادعمنا على Ko-fi", "★ VIP شهري  •  €5 / شهر", "تفعيل VIP",
      "★ تفعيل VIP — أدخل إيميل Ko-fi أو كود NP-XXXXXX", "مسح", "تفعيل VIP", "إلغاء",
      "تم مسح عضوية VIP", "انتهت صلاحية VIP — جدّد عبر Ko-fi", "كود VIP مرتبط بجهاز PS5 آخر (جهاز واحد فقط)", "إيميل أو كود VIP غير صحيح" },
    /* 12 -> FA */
    { "اشتراک VIP (€5/ماه): دانلود فوق‌سریع، دسترسی زودهنگام به پورت‌های جدید PS5، رأی‌گیری و تالار افتخار!",
      "حمایت در Ko-fi", "★ اشتراک VIP • €5 / ماه", "فعال‌سازی VIP",
      "★ دسترسی VIP — ایمیل Ko-fi یا کد NP-XXXXXX را وارد کنید", "پاک کردن", "تأیید VIP", "لغو",
      "اشتراک VIP پاک شد", "اشتراک VIP منقضی شد — در Ko-fi تمدید کنید", "کد VIP به یک PS5 دیگر متصل است (حداکثر ۱ دستگاه)", "ایمیل Ko-fi یا کد VIP نامعتبر است" },
    /* 13 -> ID */
    { "VIP (€5/bln): Unduhan Super Cepat, Akses Awal ke port PS5 baru, Polling Game & Hall of Fame!",
      "Dukung di Ko-fi", "★ Supporter VIP • €5 / Bln", "Email Ko-fi / Kode VIP",
      "★ Akses VIP — Masukkan Email Ko-fi atau Kode NP-XXXXXX", "Hapus", "Verifikasi", "Batal",
      "Keanggotaan VIP dihapus", "VIP kedaluwarsa — perpanjang di Ko-fi", "VIP sudah terhubung ke PS5 lain (maks. 1)", "Email Ko-fi atau kode VIP tidak valid" },
    /* 14 -> UR */
    { "VIP (€5/ماہ): تیز ترین ڈاؤن لوڈ، نئی PS5 گیمز تک ارلی ایکسیس، گیم پولز اور ہال آف فیم!",
      "Ko-fi پر سپورٹ کریں", "★ VIP سپورٹر • €5 / ماہ", "VIP فعال کریں",
      "★ VIP رسائی — Ko-fi ای میل یا NP-XXXXXX کوڈ درج کریں", "صاف کریں", "تصدیق کریں", "منسوخ",
      "VIP رکنیت صاف کر دی گئی", "VIP ختم ہو گیا — Ko-fi پر تجدید کریں", "VIP پہلے سے دوسرے PS5 سے منسلک ہے (صرف 1 کنسول)", "غلط Ko-fi ای میل یا VIP کوڈ" }
};

static inline const NpLangVip *np_lang_vip_get(int choice, int ps5_sys_lang) {
    int idx = (choice <= 0) ? np_lang_from_ps5_sys(ps5_sys_lang) : (choice - 1);
    if (idx < 0 || idx >= NP_LANG_STR_COUNT) idx = 0;
    return &k_lang_vip[idx];
}

#endif /* NP_LANG_H */
