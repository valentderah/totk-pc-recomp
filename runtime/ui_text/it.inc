// Italian UI strings included into text_it[] in runtime/ui_text.c.
    SWKBD("Inserimento testo", "Inserisci un nome", "Cavallo", "OK", "Annulla", "Controller: A = OK, B = Annulla"),

    [UI_MENU_TITLE] = "Impostazioni",
    [UI_MENU_TAB_SCREEN] = "Schermo",
    [UI_MENU_TAB_GAME] = "Gioco",
    [UI_MENU_TAB_MODS] = "Mod",
    [UI_MENU_TAB_SOUND] = "Audio",
    [UI_MENU_TAB_CONTROLS] = "Comandi",
    [UI_MENU_TAB_AMIIBO] = "Amiibo",
    [UI_MENU_TAB_ADVANCED] = "Avanzate",
    [UI_MENU_CONTINUE] = "Continua",
    [UI_MENU_QUIT] = "Esci dal gioco",
    [UI_MENU_ON] = "Sì",
    [UI_MENU_OFF] = "No",
    [UI_MENU_AUTO] = "Automatico",
    [UI_MENU_DEFAULT_MARK] = "predefinito",
    [UI_MENU_AFTER_RESTART] = "dopo il riavvio",
    [UI_MENU_SET_BY_ENV] = "impostato da una variabile d'ambiente",
    [UI_MENU_SAVE_FAILED] = "impossibile salvare le impostazioni",
    [UI_MENU_VERSION] = "TotK Recomp %s, gioco %s",
    [UI_MENU_UPDATES] = "Aggiornamenti",
    [UI_MENU_UPDATE_DESC] = "Cerca una nuova versione di TotK Recomp e scegli un canale di aggiornamento.",
    [UI_MENU_UPDATE_CHECK] = "Cerca aggiornamenti",
    [UI_MENU_UPDATE_STABLE] = "Stabile",
    [UI_MENU_UPDATE_PREVIEW] = "Anteprima",
    [UI_MENU_UPDATE_CHECKING] = "Ricerca aggiornamenti...",
    [UI_MENU_UPDATE_CURRENT] = "Hai la versione più recente.",
    [UI_MENU_UPDATE_AVAILABLE] = "Aggiornamento disponibile: %s",
    [UI_MENU_UPDATE_FAILED] = "Aggiornamento non riuscito. Controlla la connessione e riprova.",
    [UI_MENU_UPDATE_INSTALL] = "Aggiorna",
    [UI_MENU_UPDATE_WARNING] = "Salva la partita prima di continuare. Il gioco si chiuderà al termine del download.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Download in corso...",
    [UI_MENU_UPDATE_NOTES] = "Novità",
    [UI_MENU_FULLSCREEN] = "Schermo intero",
    [UI_MENU_FULLSCREEN_DESC] = "Il gioco riempie lo schermo; F11 lo attiva e disattiva.",
    [UI_MENU_WINDOW_SIZE] = "Dimensione finestra",
    [UI_MENU_WINDOW_SIZE_DESC] = "Dimensione della finestra del gioco quando non è a schermo intero.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Personalizzata",
    [UI_MENU_PRESENT] = "Presentazione",
    [UI_MENU_PRESENT_DESC] = "Come i fotogrammi completati arrivano sullo schermo.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox",
    [UI_MENU_PRESENT_VSYNC] = "VSync",
    [UI_MENU_PRESENT_IMMEDIATE] = "Immediata",
    [UI_MENU_PRESENT_IN_USE] = "in uso: %s",
    [UI_MENU_GPU] = "Scheda grafica",
    [UI_MENU_GPU_DESC] = "Il dispositivo Vulkan che disegna il gioco.",
    [UI_MENU_GPU_AUTO] = "Automatica",
    [UI_MENU_PERF_OVERLAY] = "Indicatore prestazioni",
    [UI_MENU_PERF_OVERLAY_DESC] = "Fotogrammi al secondo nell'angolo in alto a destra. Completo aggiunge i tempi dei "
                                  "fotogrammi con un grafico, il carico di CPU, GPU e memoria, le temperature e le "
                                  "attese del thread di rendering. F10 cambia modalità.",
    [UI_MENU_PERF_OFF] = "No",
    [UI_MENU_PERF_FPS] = "FPS",
    [UI_MENU_PERF_FULL] = "Completo",
    [UI_PERF_LINE_FPS] = "%.0f fps",
    [UI_PERF_LINE_FPS_GEN] = "%.0f fps disegnati, %.0f mostrati",
    [UI_MENU_GRAPHICS] = "Immagine",
    [UI_MENU_OUTPUT_RES] = "Risoluzione del gioco",
    [UI_MENU_OUTPUT_RES_DESC] = "La dimensione in cui il gioco disegna immagine e interfaccia. Sopra 1920 x 1080 il "
                                "gioco richiede più memoria video e tempo GPU. Un formato più largo (21:9) allarga la "
                                "visuale della telecamera e sposta l'HUD negli angoli dello schermo; uno più alto "
                                "(16:10, Steam Deck) lo sposta sui bordi superiore e inferiore.",
    [UI_MENU_HUD_WIDTH] = "Larghezza HUD",
    [UI_MENU_HUD_WIDTH_DESC] = "Su uno schermo più largo di 16:9, quanto distano i lati sinistro e destro dell'HUD. "
                               "Schermo intero li mette ai bordi dello schermo; 21:9 o 16:9 mantiene l'HUD al centro "
                               "dello schermo, in un'area di quel formato. Un layout mancante viene creato in "
                               "background e usato dopo il riavvio.",
    [UI_MENU_HUD_WIDTH_FULL] = "Schermo intero",
    [UI_MENU_RENDER_SCALE] = "Scala di rendering 3D",
    [UI_MENU_RENDER_SCALE_DESC] = "Dimensione della scena 3D rispetto alla risoluzione del gioco; l'FSR del gioco la "
                                  "porta a quella dimensione. Sopra il 100 % smussa i bordi seghettati "
                                  "(supersampling) con un alto costo per la GPU.",
    [UI_MENU_RENDER_SCALE_GAME] = "Gioco (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Risoluzione dinamica",
    [UI_MENU_DYNAMIC_RES_DESC] = "Permette al gioco di ridurre la scena 3D al 90 o all'80 %. Il gioco decide in base "
                                 "a una stima fatta per Switch che ignora la tua GPU, quindi le scene ampie scendono "
                                 "anche su un PC veloce. No mantiene la scala di rendering.",
    [UI_MENU_UPSCALER] = "Ridimensionamento alla finestra",
    [UI_MENU_UPSCALER_DESC] = "Come viene ridimensionata l'immagine quando la finestra è più grande della risoluzione "
                              "del gioco. FSR mantiene bordi e dettagli più nitidi del bilineare.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1",
    [UI_MENU_UPSCALER_BILINEAR] = "Bilineare",
    [UI_MENU_ASPECT] = "Forma dell'immagine",
    [UI_MENU_ASPECT_DESC] = "Quando la forma della finestra differisce da quella della risoluzione del gioco "
                            "(un'immagine 16:9 su uno schermo 21:9): mantenere la forma con bande nere o allungarla "
                            "sulla finestra.",
    [UI_MENU_ASPECT_FIT] = "Bande nere",
    [UI_MENU_ASPECT_STRETCH] = "Allunga",
    [UI_MENU_MOVIE_ASPECT] = "Forma dei filmati",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Quando la risoluzione del gioco non è 16:9, mantenere la forma originale dei "
                                  "filmati con bande nere o allungarli sull'intera immagine. Si applica dal filmato "
                                  "successivo.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Bande nere",
    [UI_MENU_MOVIE_ASPECT_STRETCH] = "Allunga",
    [UI_MENU_FOV] = "Campo visivo",
    [UI_MENU_FOV_DESC] = "Quanta parte del mondo mostra la telecamera, in percentuale di quella del gioco. Solo "
                         "versione 1.4.3 del gioco.",
    [UI_MENU_VERT_PLUS] = "Mantieni la larghezza 16:9",
    [UI_MENU_VERT_PLUS_DESC] = "Sugli schermi più stretti di 16:9 (Steam Deck, 16:10, 4:3) la telecamera mostra la stessa larghezza del mondo che in 16:9, e di più sopra e sotto. Nessun effetto a 16:9 o più largo.",
    [UI_MENU_SHADOW_RES] = "Dimensione della mappa delle ombre",
    [UI_MENU_SHADOW_RES_DESC] = "Dimensione della mappa delle ombre del sole. Quella del gioco cambia con la visuale, "
                                "fino a circa 400 vicino al suolo, quindi le ombre delle foglie sembrano squadrate e "
                                "saltano; una dimensione fissa le mantiene ferme e più nitide. Sopra 1024 le ombre "
                                "costano più tempo GPU e memoria video.",
    [UI_MENU_SHADOW_RES_GAME] = "Gioco (variabile)",
    [UI_MENU_ANISO] = "Filtro delle texture",
    [UI_MENU_ANISO_DESC] = "Filtro anisotropico delle texture: terreno, strade e muri visti di sbieco restano nitidi "
                           "in lontananza invece di sfocarsi. Gioco: il livello che chiede il gioco, come su Switch.",
    [UI_MENU_ANISO_GAME] = "Gioco",
    [UI_MENU_LOD_STEADY] = "Dettaglio stabile sotto carico",
    [UI_MENU_LOD_STEADY_DESC] = "Salta l'impostazione del gioco che riduce il dettaglio di modelli e texture quando i "
                                "fotogrammi al secondo calano, come fa la mod per emulatore Disable LOD Quality "
                                "Reduction. Versioni del gioco 1.1.0, 1.2.1 e 1.4.3. Lasciala disattivata sui PC poco "
                                "potenti: lì questa riduzione mantiene alti i fotogrammi al secondo.",
    [UI_MENU_SHARPNESS] = "Nitidezza FSR",
    [UI_MENU_SHARPNESS_DESC] = "Nitidezza dopo il ridimensionamento FSR; 0 la disattiva.",
    [UI_MENU_COLOR] = "Colore",
    [UI_MENU_COLOR_PRESET] = "Profilo colore",
    [UI_MENU_COLOR_PRESET_DESC] = "Imposta i quattro valori qui sotto. Vivido: più contrasto e saturazione, ombre un "
                                  "po' più aperte (pensato per schermi OLED). Nitidezza: un po' più di contrasto, "
                                  "saturazione e luminosità. Cambiare un valore porta il profilo a Personalizzato. "
                                  "L'HUD cambia con l'immagine; questo menu no.",
    [UI_MENU_COLOR_DEFAULT] = "Quello del gioco",
    [UI_MENU_COLOR_VIVID] = "Vivido (OLED)",
    [UI_MENU_COLOR_CLARITY] = "Chiarezza",
    [UI_MENU_COLOR_CUSTOM] = "Personalizzato",
    [UI_MENU_COLOR_BRIGHTNESS] = "Luminosità",
    [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Aggiunta a ogni colore; 0 la lascia invariata.",
    [UI_MENU_COLOR_CONTRAST] = "Contrasto",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Allontana i colori dal grigio medio (sopra il 100 %) o li avvicina; 100 % li "
                                    "lascia invariati.",
    [UI_MENU_COLOR_SATURATION] = "Saturazione",
    [UI_MENU_COLOR_SATURATION_DESC] = "Intensità del colore rispetto al grigio; 100 % la lascia invariata.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Sotto 1 schiarisce i toni scuri e medi, sopra 1 li scurisce; 1 li lascia invariati.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "Uscita HDR",
    [UI_MENU_HDR_DESC] = "Luci brillanti su uno schermo HDR. Richiede l'HDR attivo in Windows («Usa HDR») o un "
                         "compositor Wayland con gestione del colore; senza, l'immagine resta SDR. Si applica dopo il "
                         "riavvio. Il profilo colore sopra è per l'SDR e non si usa in HDR.",
    [UI_MENU_HDR_PEAK] = "Luminosità di picco",
    [UI_MENU_HDR_PEAK_DESC] = "Il picco del tuo schermo in nit; le luci più brillanti si fermano lì.",
    [UI_MENU_HDR_GAME] = "Luminosità del gioco",
    [UI_MENU_HDR_GAME_DESC] = "Nit del bianco dell'immagine (bianco carta). 203 è il riferimento HDR; aumentalo in "
                              "una stanza luminosa.",
    [UI_MENU_HDR_UI] = "Luminosità di HUD e menu",
    [UI_MENU_HDR_UI_DESC] = "Nit del bianco dell'HUD e di questo menu.",
    [UI_MENU_HDR_HUE] = "Correzione tinta delle luci",
    [UI_MENU_HDR_HUE_DESC] = "I colori brillanti come fuoco e scintille tendono al bianco come nell'immagine SDR del "
                             "gioco, in accordo con la luce che emettono; 0 li mantiene completamente saturi.",
    [UI_MENU_SHADOW_SCALE] = "Risoluzione delle ombre",
    [UI_MENU_SHADOW_SCALE_DESC] = "Disegna le mappe delle ombre del sole tante volte più grandi per lato rispetto ai "
                                  "960x960 del gioco: bordi delle ombre e ombre delle foglie più nitidi. Ha effetto "
                                  "al prossimo avvio.",
    [UI_MENU_PCSS] = "Ombre morbide",
    [UI_MENU_PCSS_DESC] = "Ombre del sole nitide dove un oggetto tocca il suolo e più morbide quanto più lontano cade "
                          "l'ombra (PCSS). 0 mantiene il filtro del gioco. Ha effetto al prossimo avvio.",
    [UI_MENU_CONTACT_SHADOWS] = "Ombre di contatto",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Piccole ombre del sole che le mappe delle ombre non colgono: ai piedi, sotto le "
                                     "pietre, nell'erba e nelle pieghe. Calcolate sullo schermo dopo l'illuminazione. "
                                     "Ha effetto al prossimo avvio.",
    [UI_MENU_SHADOW_RANGE] = "Portata delle cascate di ombre",
    [UI_MENU_SHADOW_RANGE_DESC] = "Allontana i gradini in cui le ombre diventano più morbide (20, 40, 80 e 160 m nel "
                                  "gioco). Distribuisce la mappa delle ombre su più terreno: aumenta anche la "
                                  "risoluzione delle ombre. Ha effetto al prossimo avvio.",
    [UI_MENU_GRASS_RANGE] = "Distanza dell'erba",
    [UI_MENU_GRASS_RANGE_DESC] = "Fin dove cresce l'erba intorno alla telecamera (nel gioco: 62,5 m). Più alta "
                                 "mantiene visibile l'erba dei prati più lontano invece di farla spuntare appena "
                                 "davanti a te; più bassa ne disegna meno. Nella versione 1.4.3 del gioco sposta anche "
                                 "il punto in cui compaiono i fili d'erba: arrivano la radice quadrata del valore più "
                                 "lontano (il doppio a 400 %), e valori alti disegnano più erba lontana, che costa "
                                 "tempo di CPU e GPU. Ha effetto al prossimo avvio.",
    [UI_MENU_GRASS_FADE] = "Comparsa graduale dell'erba",
    [UI_MENU_GRASS_FADE_DESC] = "L'erba vicina, i fiori e i sassolini compaiono gradualmente quando ti avvicini. Nel "
                                "gioco compaiono all'improvviso. Solo per la versione 1.4.3 del gioco.",
    [UI_MENU_DRAW_DISTANCE] = "Distanza di disegno",
    [UI_MENU_DRAW_DISTANCE_DESC] = "Fino a dove il gioco mantiene lo scenario statico (oggetti del terreno, alberi, rocce, rovine, grotte). "
                                   "Più alto scala i raggi di visualizzazione e caricamento (1,20x, 1,35x, 1,50x) e allarga la "
                                   "banda LOD centrale (50 -> 60, 70, 80 m). Raggio di visualizzazione max 1000 m; raggio "
                                   "di caricamento almeno 20 m oltre e max 1050 m. Ha effetto al prossimo avvio.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Sottile (1,20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Bilanciato (1,35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Estesa (1,50x)",
    [UI_MENU_DLSS_PRESET] = "Modello DLSS",
    [UI_MENU_DLSS_PRESET_DESC] = "Quale modello DLSS viene usato. Automatico segue il consiglio di NVIDIA per ogni "
                                 "modalità: K per DLAA, Qualità e Bilanciata, M per Prestazioni, L per Ultra "
                                 "prestazioni. J: un po' meno scie dietro i personaggi in movimento, un po' più di "
                                 "sfarfallio. K: il modello più nitido in ogni modalità. M: il modello più recente di "
                                 "NVIDIA, più stabile, costa di più sulle schede RTX 20 e 30. L: il modello che "
                                 "NVIDIA regola per Ultra prestazioni. Si applica subito.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatico",
    [UI_MENU_DLSS_PRESET_K] = "K (più nitido)",
    [UI_MENU_DLSS_PRESET_J] = "J (meno scie)",
    [UI_MENU_DLSS_PRESET_M] = "M (più stabile, più lento)",
    [UI_MENU_DLSS_PRESET_L] = "L (per Ultra prestazioni)",
    [UI_MENU_DLSS_CHARS] = "Scie dei personaggi (DLSS)",
    [UI_MENU_DLSS_CHARS_DESC] = "Riduce le deboli scie dietro personaggi e animali in movimento e ciò che tengono in "
                                "mano: lì DLSS prende meno dai fotogrammi precedenti. Più forte rimuove più scie e "
                                "lascia quei bordi un po' meno levigati. Si applica subito.",
    [UI_MENU_DLSS_CHARS_OFF] = "No",
    [UI_MENU_DLSS_CHARS_LIGHT] = "Leggera",
    [UI_MENU_DLSS_CHARS_MEDIUM] = "Media",
    [UI_MENU_DLSS_CHARS_FULL] = "Completa",
    [UI_MENU_DLSS] = "Modalità di upscaling",
    [UI_MENU_DLSS_DESC] = "Nativa applica l'antialiasing alla scena 3D a piena risoluzione. Qualità, Bilanciata, "
                          "Prestazioni e Ultra prestazioni la disegnano al 67, 58, 50 e 33 %, e lasciano che "
                          "l'upscaler (DLSS o FSR 3.1) la ingrandisca, risparmiando tempo GPU; sostituiscono la scala "
                          "di rendering 3D. Ha effetto subito.",
    [UI_MENU_DLSS_DLAA] = "Nativa",
    [UI_MENU_DLSS_QUALITY] = "Qualità",
    [UI_MENU_DLSS_BALANCED] = "Bilanciata",
    [UI_MENU_DLSS_PERFORMANCE] = "Prestazioni",
    [UI_MENU_DLSS_ULTRA] = "Ultra prestazioni",
    [UI_MENU_FXAA] = "Antialiasing del gioco (FXAA)",
    [UI_MENU_FXAA_DESC] = "Lo smussamento dei bordi FXAA del gioco. Sfoca un po' i dettagli fini; con DLAA attivo non "
                          "serve.",
    [UI_MENU_REFLEX] = "Bassa latenza",
    [UI_MENU_REFLEX_DESC] = "Riduce la latenza del sistema. Sì usa NVIDIA Reflex (VK_NV_low_latency2); Sì + Boost mantiene inoltre alte le frequenze della GPU NVIDIA nelle scene limitate dalla CPU. Automatico usa Reflex su NVIDIA e AMD Anti-Lag 2 (VK_AMD_anti_lag) su AMD. Si applica dopo un riavvio.",
    [UI_MENU_REFLEX_AUTO] = "Automatico",
    [UI_MENU_REFLEX_OFF] = "No",
    [UI_MENU_REFLEX_ON] = "Sì",
    [UI_MENU_REFLEX_BOOST] = "Sì + Boost",
    [UI_MENU_SCENE_UPSCALER] = "Upscaler della scena 3D",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Un upscaler temporale per la scena 3D: bordi più lisci e meno sfarfallio, e in "
                                    "una modalità sotto Nativa disegna la scena più piccola e la ingrandisce, "
                                    "risparmiando tempo GPU. NVIDIA DLSS richiede una GPU NVIDIA RTX e " DLSS_FILE " "
                                    "accanto a " EXE_FILE "; AMD FSR 3.1 funziona su qualsiasi GPU. No mantiene il "
                                    "ridimensionamento e l'FXAA del gioco. L'HUD non viene toccato; il "
                                    "ridimensionamento e la nitidezza sopra adattano ancora l'immagine del gioco alla "
                                    "finestra. Ha effetto dopo il riavvio.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "No",
    [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: richiede una GPU NVIDIA RTX",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: " DLSS_FILE " mancante",
    [UI_MENU_FSR_SHARPNESS] = "Nitidezza FSR",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Nitidezza della scena 3D dopo AMD FSR 3.1 o FSR 4; 0 la disattiva.",
    [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: non disponibile per questa GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: mancano le librerie FSR di AMD",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: solo su Windows",
    [UI_MENU_SCENE_UPSCALER_XESS] = "Intel XeSS",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_GPU] = "XeSS: non disponibile per questa GPU",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_DLL] = "XeSS: manca libxess.dll",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_OS] = "XeSS: solo su Windows",
    [UI_MENU_FPS_LIMIT] = "Limite fotogrammi",
    [UI_MENU_FPS_LIMIT_DESC] = "Il massimo di fotogrammi al secondo che il gioco disegna. Sopra 60 è sperimentale e "
                               "richiede «Velocità del gioco secondo l'orologio».",
    [UI_MENU_FPS_30] = "30 FPS",
    [UI_MENU_FPS_40] = "40 FPS",
    [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS",
    [UI_MENU_FPS_72] = "72 FPS",
    [UI_MENU_FPS_80] = "80 FPS",
    [UI_MENU_FPS_90] = "90 FPS",
    [UI_MENU_FPS_120] = "120 FPS",
    [UI_MENU_FPS_144] = "144 FPS",
    [UI_MENU_FPS_DISPLAY] = "Frequenza del monitor",
    [UI_MENU_FPS_DISPLAY_HZ] = "Frequenza del monitor (%.0f Hz)",
    [UI_MENU_FRAME_QUEUE] = "Coda fotogrammi",
    [UI_MENU_FRAME_QUEUE_DESC] = "Il gioco inizia un fotogramma mentre il precedente attende il suo turno sullo "
                                 "schermo: molti meno fotogrammi persi al limite, fino a un fotogramma in più di "
                                 "ritardo dei comandi. Si applica subito.",
    [UI_MENU_FRAME_GEN] = "Generazione fotogrammi",
    [UI_MENU_FRAME_GEN_OFF] = "No",
    [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Un'immagine generata tra ogni due che il gioco disegna: il doppio delle immagini "
                               "sullo schermo, il gioco a metà del limite fotogrammi e i comandi circa mezzo "
                               "fotogramma più tardi. Per schermi da 120 Hz in su. Non con HDR. Si applica subito.",
    [UI_MENU_REALTIME] = "Velocità del gioco secondo l'orologio",
    [UI_MENU_REALTIME_DESC] = "Fa avanzare il gioco in tempo reale, così un fotogramma lento non rallenta il gioco.",
    [UI_MENU_CLOTH_REALTIME] = "Tessuti secondo l'orologio",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Fa avanzare in tempo reale anche tessuti e capelli.",
    [UI_MENU_HIGHFPS_FIX] = "Correzioni per alti FPS",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corregge la fisica che sbaglia sopra i 30 fotogrammi al secondo e gli oggetti che "
                                 "restano trasparenti o invisibili sopra i 60.",
    [UI_MENU_CLIMB_FIX] = "Correzione arrampicata",
    [UI_MENU_CLIMB_FIX_DESC] = "Mantiene a piena velocità l'arrampicata su pareti e scale sopra i 60 fotogrammi al "
                               "secondo, così Link arriva in cima.",
    [UI_MENU_GAME_LANG] = "Lingua del gioco",
    [UI_MENU_GAME_LANG_DESC] = "Lingua dei testi e delle voci del gioco.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatica",
    [UI_MENU_OPERATION_MODE] = "Modalità console",
    [UI_MENU_OPERATION_MODE_DESC] = "Se il gioco crede di essere in modalità TV o portatile.",
    [UI_MENU_MODE_DOCKED] = "Modalità TV",
    [UI_MENU_MODE_HANDHELD] = "Modalità portatile",
    [UI_MENU_ASSUME_FOCUS] = "Continua in background",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Sì (predefinito): il gioco continua mentre sei in un'altra finestra, e la tastiera "
                                  "resta inattiva finché la finestra non torna in primo piano. No: si mette in pausa "
                                  "quando la finestra perde il focus, come su Switch premendo Home; un caricamento "
                                  "interrotto così può bloccarsi per sempre.",
    [UI_MENU_SAVE_PROFILE] = "Profilo di salvataggio", [UI_MENU_PLAYER] = "Giocatore %d",
    [UI_MENU_SAVE_PROFILE_DESC] = "Ogni giocatore ha i propri salvataggi, salvataggi rapidi e tempo di gioco. Il cambio di profilo riavvia il gioco.",
    [UI_MENU_PLAY_TIME] = "Tempo di gioco",
    [UI_MENU_PLAY_TIME_DESC] = "Tempo passato nel gioco in tutte le sessioni, contato mentre la finestra del gioco ha "
                               "il focus e il gioco disegna fotogrammi. Salvato in playtime.txt nella cartella del "
                               "profilo, accanto ai salvataggi.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min",
    [UI_MENU_PLAY_TIME_SESSION] = "questa sessione: %s",
    [UI_MENU_MODS_BUILTIN] = "Integrate nel port",
    [UI_MENU_MODS_INSTALLED] = "Mod installate",
    [UI_MENU_MODS_NONE] = "Ancora nessuna mod. Estrai una mod nella cartella mods, una cartella per mod con la sua "
                          "cartella romfs dentro, e riavvia il gioco. Anche TKMM può esportare lì le sue mod unite in "
                          "una cartella.",
    [UI_MENU_MODS_OPEN] = "Apri cartella mod",
    [UI_MENU_MODS_OPEN_DESC] = "Mostra la cartella da cui il gioco carica le mod. Viene creata se manca.",
    [UI_MENU_MODS_ROW_DESC] = "File del gioco sostituiti: %u. Nuovi file aggiunti: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u dei suoi file provengono da %s, che è più in alto nell'elenco.",
    [UI_MENU_MODS_MOVE_HINT] = "Il pulsante superiore o Ctrl+Su la sposta in alto, il pulsante sinistro o Ctrl+Giù in "
                               "basso. Quando due mod cambiano lo stesso file, vince quella più in alto. Le modifiche "
                               "si applicano dopo il riavvio.",
    [UI_MENU_MODS_EMPTY] = "Questa cartella non contiene file romfs, exefs o cheats.",
    [UI_MENU_MODS_SUBSDK] = "Questa mod porta il proprio codice di gioco (un plugin subsdk o un main sostituito). Il "
                            "port non può caricare moduli di codice, quindi l'intera mod resta disattivata.",
    [UI_MENU_MODS_EXEFS_LATER] = "Questa mod modifica il codice del gioco (exefs). Il gioco integra le patch al "
                                 "prossimo avvio (una ricostruzione di qualche minuto); fino ad allora l'intera mod "
                                 "resta disattivata.",
    [UI_MENU_MODS_CHEATS] = "Trucchi: %d. Attivali nella scheda Trucchi.",
    [UI_MENU_MODS_CHEATS_FILE] = "I trucchi per questa versione del gioco vengono letti all'avvio da cheats\\%s in "
                                 "questa mod.",
    [UI_MENU_MODS_BAD_NAME] = "Il nome della cartella contiene |, che l'elenco delle mod usa tra i nomi. Rinomina la "
                              "cartella.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u dei suoi file sono fatti per un'altra versione del gioco e vengono esclusi. "
                                   "Cerca una versione di questa mod fatta per la tua versione del gioco.",
    [UI_MENU_MODS_UNUSED] = "non usato",
    [UI_MENU_MODS_FPS60] = "Patch 60 FPS",
    [UI_MENU_MODS_FPS60_DESC] = "La patch del port per 60 fotogrammi al secondo. Si imposta con il limite fotogrammi "
                                "nella scheda Gioco.",
    [UI_MENU_MODS_RES] = "Patch risoluzione",
    [UI_MENU_MODS_RES_DESC] = "La patch del port per risoluzioni sopra 1080p. Si imposta con la risoluzione del gioco "
                              "nella scheda Schermo.",
    [UI_MENU_MODS_QUICKMENU] = "Correzione menu rapido",
    [UI_MENU_MODS_QUICKMENU_DESC] = "La correzione del port per lo sfondo nero dei menu di armi, scudi e materiali a "
                                    "60 FPS.",
    [UI_MENU_VOLUME] = "Volume",
    [UI_MENU_VOLUME_DESC] = "Volume generale del gioco.",
    [UI_MENU_VOLUME_MUSIC] = "Volume musica",
    [UI_MENU_VOLUME_MUSIC_DESC] = "Volume della musica di sottofondo.",
    [UI_MENU_VOLUME_SFX] = "Volume effetti",
    [UI_MENU_VOLUME_SFX_DESC] = "Volume degli effetti sonori.",
    [UI_MENU_VOLUME_VOICE] = "Volume voci",
    [UI_MENU_VOLUME_VOICE_DESC] = "Volume delle voci dei personaggi.",
    [UI_MENU_AUDIO_CHANNELS] = "Altoparlanti",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Uscita stereo o surround 5.1. Automatico sceglie 5.1 quando la configurazione "
                                    "degli altoparlanti di Windows ha sei o più canali. Si applica dopo il riavvio.",
    [UI_MENU_CHANNELS_AUTO] = "Automatico",
    [UI_MENU_CHANNELS_STEREO] = "Stereo",
    [UI_MENU_CHANNELS_51] = "Surround 5.1",
    [UI_MENU_AUDIO_DEVICE] = "Dispositivo di uscita",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Dove viene riprodotto l'audio. Predefinito di sistema segue il dispositivo "
                                  "predefinito di Windows. Se il dispositivo scelto viene scollegato, l'audio passa "
                                  "al predefinito di sistema finché non viene ricollegato. Si applica subito.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "Predefinito di sistema",
    [UI_MENU_MOTION] = "Comandi di movimento",
    [UI_MENU_MOTION_DESC] = "Mira con il giroscopio del controller.",
    [UI_MENU_GYRO_CALIBRATION] = "Correzione deriva giroscopio",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Sottrae la deriva a riposo del controller, misurata con la riga di "
                                      "calibrazione qui sotto. I valori misurati restano salvati anche quando è "
                                      "disattivata.",
    [UI_MENU_GYRO_CALIBRATE] = "Calibra giroscopio",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Misura la deriva a riposo del giroscopio e la rimuove. Appoggia il controller o "
                                    "tienilo fermo per due secondi.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Calibrazione...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, calibrato",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Calibrazione non riuscita",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "Il controller si è mosso: tienilo fermo e riprova",
    [UI_MENU_GYRO_AUTO_BIAS] = "Apprendimento deriva a riposo",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Apprende la deriva rimasta nel giroscopio ogni volta che il controller è fermo "
                                    "su un tavolo, e la sottrae. Per una mira con l'arco che scivola lentamente anche "
                                    "dopo la calibrazione. Un controller tenuto in mano non viene usato per "
                                    "l'apprendimento. Sperimentale.",
    [UI_MENU_RUMBLE_STRENGTH] = "Intensità della vibrazione",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "Quanto forte vibra il controller.",
    [UI_MENU_RUMBLE_CURVE] = "Curva della vibrazione",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Valori più bassi rendono più forte la vibrazione debole.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Vibrazione dei grilletti (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Fa vibrare anche i grilletti di un controller Xbox.",
    [UI_MENU_PERF_OVERLAY_PAD] = "Scorciatoia overlay prestazioni",
    [UI_MENU_PERF_OVERLAY_PAD_DEFAULT] = "Predefinito (L3 + R3)",
    [UI_MENU_GROUP_SHORTCUTS] = "Scorciatoie",
    [UI_MENU_PAD_GUIDE] = "Home / Guide",
    [UI_MENU_MENU_KEY] = "Tasto menu impostazioni",
    [UI_MENU_MENU_KEY_DESC] = "Tasto della tastiera che apre e chiude il menu impostazioni. Canc lo disattiva.",
    [UI_MENU_MENU_ESC] = "Esc apre il menu impostazioni",
    [UI_MENU_MENU_ESC_DESC] = "Se disattivato, Esc non apre il menu né rilascia il cursore in gioco. Esc chiude comunque un menu aperto.",
    [UI_MENU_MENU_PAD] = "Pulsante menu impostazioni",
    [UI_MENU_MENU_PAD_DESC] = "Pulsante o combinazione del controller che apre e chiude il menu impostazioni.",
    [UI_MENU_PERF_OVERLAY_KEY] = "Tasto overlay prestazioni",
    [UI_MENU_PERF_OVERLAY_KEY_DESC] = "Tasto della tastiera per cambiare l'overlay prestazioni (No, FPS, Completo). Canc lo disattiva.",
    [UI_MENU_PERF_OVERLAY_PAD_DESC] = "Predefinito: premi entrambe le levette per cambiare l'overlay. No: entrambi i "
                                     "clic passano normalmente al gioco. F10 resta disponibile.",
    [UI_MENU_PAD_LAYOUT] = "Disposizione dei pulsanti",
    [UI_MENU_PAD_LAYOUT_DESC] = "Quale pulsante è A. Nintendo: quello a destra, come su Switch. Xbox: quello in "
                                "basso, come indicato su un controller Xbox (croce su un controller PlayStation). "
                                "Automatico sceglie Nintendo per i controller con scritte Nintendo e Xbox per gli "
                                "altri. Il controller mostrato nei suggerimenti del gioco si sceglie in Icone dei "
                                "pulsanti.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatico",
    [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A a destra)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A in basso)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "in uso: %s",
    [UI_MENU_PROMPTS] = "Icone dei pulsanti",
    [UI_MENU_PROMPTS_DESC] = "Di quale controller sono i pulsanti mostrati nei suggerimenti del gioco. Nintendo: "
                             "quelli del gioco. Xbox: LB, RB, LT, RT, Menu, View e una croce, e A, B, X e Y come "
                             "indicati sul pulsante che preme la disposizione sopra (con Nintendo (A a destra) il "
                             "pulsante destro è indicato come B, quindi i suggerimenti per A mostrano B). "
                             "PlayStation: i simboli di un controller PlayStation (○ × △ □, L1, R1, L2, R2, Options e "
                             "Share), sul pulsante che preme la disposizione sopra. PC: i tasti e i pulsanti del "
                             "mouse della disposizione predefinita della tastiera (E, Maiusc, Spazio, clic "
                             "sinistro...) e il mouse per la telecamera. Il gioco legge i suggerimenti all'avvio, "
                             "quindi cambiano dopo il riavvio. Fanno parte dei file del gioco, quindi un pulsante che "
                             "riassegni in Comandi mantiene sullo schermo il suo vecchio suggerimento.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo",
    [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation",
    [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_AUTO] = "Automatico",
    [UI_MENU_PROMPTS_LIVE] = "In tempo reale (il dispositivo in uso)",
    [UI_MENU_PROMPTS_MISSING] = "file delle icone mancanti: esegui di nuovo l'installazione",
    [UI_MENU_PROMPTS_FAILED] = "file delle icone danneggiati: esegui di nuovo l'installazione",
    [UI_MENU_PROMPTS_RESTART] = "le icone cambiano dopo il riavvio",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "disattivato con una risoluzione del gioco non 16:9",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "nessun layout per questo formato: esegui di nuovo l'installazione",
    [UI_MENU_OUTPUT_RES_PREPARING] = "layout in preparazione in background; usato al prossimo avvio",
    [UI_MENU_PROMPTS_PREPARING] = "file delle icone in preparazione in background; usati al prossimo avvio",
    [UI_MENU_PREPARE_RETRY] = "Riprova",
    [UI_MENU_PREPARE_RETRY_DESC] = "Riavvia gli strumenti dell'installazione per creare in background il layout "
                                   "dell'interfaccia o i file delle icone dei pulsanti mancanti. Il gioco continua; "
                                   "li usa dal prossimo avvio.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "gli strumenti dell'installazione non sono partiti: esegui di nuovo "
                                     "l'installazione",
    [UI_MENU_PROMPTS_OFF_MODS] = "disattivato: una mod RomFS sostituisce i loro file",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "disattivato finché TOTK_ROMFS_PATCHES è impostato",
    [UI_MENU_RESTART] = "Riavvia ora",
    [UI_MENU_RESTART_DESC] = "Chiude il gioco e lo riavvia con le nuove icone. I progressi dall'ultimo salvataggio "
                             "vanno persi.",
    [UI_MENU_RESTART_CONFIRM] = "Riavviare il gioco ora? I progressi dall'ultimo salvataggio vanno persi.",
    [UI_MENU_RESTART_YES] = "Riavvia",
    [UI_MENU_RESTART_SAVING] = "Il gioco sta salvando: il riavvio sarà possibile tra un momento.",
    [UI_MENU_GROUP_STICKS] = "Levette analogiche",
    [UI_MENU_LSTICK_DEADZONE] = "Zona morta levetta sinistra",
    [UI_MENU_RSTICK_DEADZONE] = "Zona morta levetta destra",
    [UI_MENU_STICK_DEADZONE_DESC] = "Quanto deve muoversi una levetta prima che il gioco se ne accorga. Aumentala se "
                                    "il personaggio o la telecamera si muovono da soli: lascia la levetta, leggi "
                                    "«levetta ora» e imposta la zona morta qualche punto sopra.",
    [UI_MENU_STICK_DEADZONE_NOW] = "levetta ora: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Telecamera con mouse",
    [UI_MENU_MOUSE_MODE_DESC] = "Diretta: la telecamera gira di quanto si sposta il mouse, come in un gioco per PC, "
                                "senza zona morta né curva della levetta. Emulazione levetta: il mouse fa da levetta destra.",
    [UI_MENU_MOUSE_STICK] = "Emulazione levetta",
    [UI_MENU_MOUSE_DIRECT] = "Diretta",
    [UI_MENU_MENU_CURSOR] = "Mouse nei menu del gioco",
    [UI_MENU_MENU_CURSOR_DESC] = "Nei menu del gioco stesso (schermata del titolo, inventario, negozi, scelte nei "
                                 "dialoghi) appare il puntatore: l'elemento sotto di esso viene selezionato, il clic "
                                 "sinistro conferma, il clic destro torna indietro. Solo se per ultimi sono stati "
                                 "usati il mouse o un tasto, così con un controller i menu restano invariati (gioco "
                                 "1.4.3).",
    [UI_MENU_MAP_CLICK] = "Clic sinistro sulla mappa",
    [UI_MENU_MAP_CLICK_DESC] = "Sulla mappa del Purah Pad, il tasto sinistro del mouse preme A sul cursore della "
                               "mappa invece del pulsante a cui è assegnato (Y per impostazione predefinita). "
                               "Richiede «Mouse nei menu del gioco» (gioco 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Clic nei dialoghi",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "Mentre è aperto un riquadro di dialogo, il clic sinistro preme B (prosegue il "
                                    "testo e ne salta lo scorrimento) e il clic destro preme A, invece dei pulsanti a "
                                    "cui sono assegnati (Y per impostazione predefinita, che apre il registro dei "
                                    "dialoghi, e ZL). Le scelte nei dialoghi mantengono il puntatore: il clic "
                                    "sinistro sceglie (gioco 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Puntatore del gioco",
    [UI_MENU_POINTER_IMAGE_DESC] = "Mentre il cursore non è catturato (menu del gioco, questo menu, dopo Esc), la "
                                   "finestra mostra una propria punta di freccia dorata invece della freccia di "
                                   "sistema, dimensionata secondo la scala dello schermo.",
    [UI_GAME_EXIT] = "Esci al desktop",
    [UI_GAME_EXIT_CONFIRM] = "Uscire al desktop?\nI progressi dall'ultimo salvataggio andranno persi.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Uscire al desktop?",
    [UI_GAME_EXIT_YES] = "Esci",
    [UI_MENU_EXIT_BUTTONS] = "Esci al desktop nei menu del gioco",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Mostra «Esci al desktop» nella scheda Sistema del menu di pausa (sopra il ritorno alla schermata "
        "del titolo) e in fondo al menu del titolo, dove una Switch 2 senza il pacchetto di aggiornamento "
        "mostra Nintendo Switch 2 Edition. Chiede prima, poi chiude il gioco come «Esci dal gioco»: "
        "i progressi dall'ultimo salvataggio vanno persi. Solo versione 1.4.3 del gioco.",
    [UI_GAME_EXIT_CLOSING] = "Chiusura del gioco...",
    [UI_MENU_QUICKSAVE] = "Salvataggio/caricamento rapido",
    [UI_MENU_QUICKSAVE_DESC] = "Un tasto salva subito la partita e un altro carica quel salvataggio (le due righe qui "
                               "sotto: F6 e F7 per impostazione predefinita, come in Half-Life), senza nessun menu "
                               "sullo schermo. Solo tasti della tastiera e del mouse, solo gioco 1.4.3. Il "
                               "salvataggio rapido chiede al gioco uno dei suoi salvataggi automatici, quindi "
                               "sostituisce il salvataggio automatico più vecchio (il salvataggio manuale resta), ne "
                               "conserva una copia come salvataggio rapido (la cartella quicksave del profilo) e "
                               "mostra \"Partita salvata\" in alto nell'immagine. Il caricamento rapido mantiene "
                               "l'immagine su \"Caricamento del salvataggio rapido\" mentre scorre di nascosto "
                               "l'elenco dei caricamenti del gioco, e il gioco carica il salvataggio rapido (circa 5 "
                               "s). Dove il gioco non farebbe da sé un salvataggio automatico (una scena "
                               "d'intermezzo, un dialogo), non viene salvato nulla e la riga lo indica.",
    [UI_MENU_QUICKSAVE_KEY] = "Tasto salvataggio rapido",
    [UI_MENU_QUICKLOAD_KEY] = "Tasto caricamento rapido",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "Il tasto che avvia il salvataggio o il caricamento rapido; F6 e F7 per "
                                   "impostazione predefinita, come in Half-Life. Seleziona la cella e premi un tasto "
                                   "o un pulsante del mouse; Canc lascia quell'azione senza tasto. Mentre il "
                                   "salvataggio rapido è attivo, i due tasti non fanno nient'altro (una nota appare "
                                   "quando anche un'assegnazione usa il tasto). totk.ini accetta qualsiasi nome di "
                                   "tasto delle assegnazioni (quicksave_key, quickload_key).",
    [UI_QS_SAVED] = "Partita salvata",
    [UI_QS_LOADING] = "Caricamento del salvataggio rapido",
    [UI_QS_NOT_NOW] = "Il salvataggio rapido non è possibile ora",
    [UI_QS_NONE] = "Non c'è ancora un salvataggio rapido (lo crea il tasto di salvataggio rapido)",
    [UI_QS_FAILED] = "Salvataggio rapido non riuscito: vedi totk.log",
    [UI_QS_LOAD_FAILED] = "Caricamento rapido non riuscito: vedi totk.log",
    [UI_MENU_MOUSE_SENS] = "Sensibilità telecamera con mouse",
    [UI_MENU_MOUSE_SENS_DESC] = "Quanto velocemente il mouse gira la telecamera.",
    [UI_MENU_MOUSE_STRIP_VERTICAL] = "Mouse verticale nelle liste rapide",
    [UI_MENU_MOUSE_STRIP_VERTICAL_DESC] = "Con la modalità mouse diretta, il movimento verticale invia passi su e giù sullo stick destro nelle liste del D-pad (per mod 2D come Material Columns). Avanza solo l'asse dominante per volta.",
    [UI_MENU_WALK_KEY] = "Tasto camminata",
    [UI_MENU_WALK_KEY_DESC] = "Tienilo premuto per inclinare solo in parte le levette della tastiera, così la "
                              "tastiera cammina invece di correre. La scala di camminata stabilisce quanto. "
                              "Controller e mouse non sono coinvolti.",
    [UI_MENU_WALK_KEY_TAKEN] = "anche %s",
    [UI_MENU_TOGGLE_ZL] = "Attiva/disattiva ZL",
    [UI_MENU_TOGGLE_ZL_DESC] = "Premi il tasto della tastiera o del mouse assegnato a ZL per tenerlo premuto e premilo di nuovo per rilasciarlo. I comandi del controller restano invariati.",
    [UI_MENU_WALK_SCALE] = "Scala di camminata",
    [UI_MENU_WALK_SCALE_DESC] = "L'inclinazione delle levette della tastiera mentre il tasto camminata è premuto. "
                                "Metà è camminare, l'inclinazione completa correre.",
    [UI_MENU_FREECAM] = "Telecamera libera",
    [UI_MENU_FREECAM_DESC] = "Permette a una combinazione o a un tasto qui sotto di staccare la visuale da Link e "
                             "farla volare. Disattivata per impostazione predefinita: così il codice della telecamera "
                             "del gioco funziona come in origine. Ha effetto dopo il riavvio. Versioni 1.1.0 e 1.4.3 "
                             "del gioco.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Attiva «Telecamera libera» qui sopra, poi riavvia",
    [UI_MENU_FREECAM_PAD] = "Combo telecamera libera",
    [UI_MENU_FREECAM_PAD_DESC] = "Pulsanti del controller premuti insieme che portano la visuale attraverso tre fasi: "
                                 "lascia Link e vola, resta dove è stata lasciata mentre Link continua a muoversi, e "
                                 "torna indietro. Mentre vola il gioco non riceve input: la levetta sinistra la fa "
                                 "volare lungo la visuale e di lato, i grilletti in su e in giù, la levetta destra la "
                                 "gira, e ogni pressione di L o R dimezza o raddoppia la velocità. Quando è ferma, "
                                 "Link cammina dove punta la levetta sinistra sullo schermo. Versioni 1.1.0 e 1.4.3 del gioco.",
    [UI_MENU_FREECAM_PAD_V143] = "Solo versioni 1.1.0 e 1.4.3 del gioco",
    [UI_MENU_FREECAM_KEY] = "Tasto telecamera libera",
    [UI_MENU_FREECAM_KEY_DESC] = "Un tasto che porta la visuale attraverso le stesse fasi: lascia Link e vola, resta "
                                 "ferma mentre Link continua a muoversi, e torna indietro. Mentre vola: W A S D la "
                                 "fanno volare lungo la visuale e di lato, i tasti assegnati a ZR e ZL (X e Z per "
                                 "impostazione predefinita) in su e in giù, il mouse e i tasti freccia la girano, e i "
                                 "tasti assegnati a L e R (Q e R) dimezzano o raddoppiano la velocità. Versioni 1.1.0 e "
                                 "1.4.3 del gioco.",
    [UI_MENU_GAME_V143_ONLY] = "Solo versione 1.4.3 del gioco",
    [UI_SAGE_TULIN] = "Tulin",
    [UI_SAGE_RIJU] = "Riju",
    [UI_SAGE_YUNOBO] = "Yunobo",
    [UI_SAGE_SIDON] = "Sidon",
    [UI_SAGE_TITLE] = "PATTO DEI SAGGI",
    [UI_SAGE_SUBTITLE] = "QUATTRO SAGGI · QUATTRO VOTI",
    [UI_SAGE_CHOOSE] = "Scegli una direzione",
    [UI_SAGE_HINT] = "CROCE DIREZIONALE",
    [UI_SAGE_SELECTED] = "SELEZIONE",
    [UI_SAGE_NO_VOW] = "Patto non ottenuto",
    [UI_SAGE_LOCKED] = "Bloccato",
    [UI_SAGE_DISMISSED] = "Assente",
    [UI_SAGE_COOLDOWN] = "In ricarica",
    [UI_SAGE_UNAVAILABLE] = "Non disponibile",
    [UI_SAGE_READY] = "Pronto",
    [UI_SAGE_SECONDS] = "%.0f s",
    [UI_SAGE_DPAD] = "Croce direzionale",
    [UI_SAGE_CAST] = "Usa",
    [UI_SAGE_BACK] = "Indietro",
    [UI_ACH_S_SAGE_WIND] = "Saggio del vento",
    [UI_ACH_S_SAGE_LIGHTNING] = "Saggia del fulmine",
    [UI_ACH_S_SAGE_FIRE] = "Saggio del fuoco",
    [UI_ACH_S_SAGE_WATER] = "Saggio dell’acqua",
    [UI_MENU_SAGE_COVENANT] = "Ruota dei saggi",
    [UI_MENU_SAGE_COVENANT_DESC] = "Tieni premuto L, scegli il settore in alto a sinistra e rilascia L. Usa la croce direzionale per attivare un potere o B per annullare. Il pulsante meno apre la mappa.",
    [UI_MENU_SAGE_PROMPT] = "Comandi vicino ai saggi",
    [UI_MENU_SAGE_PROMPT_LOCKED] = "Attiva la ruota dei saggi per disattivare le interazioni con A nelle vicinanze.",
    [UI_MENU_SAGE_PROMPT_DESC] = "Mostra il pulsante A vicino ai saggi. I comandi restano visibili in volo e sui veicoli.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Ritocchi di gioco",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Ritocchi di gioco",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Comandi con la rotellina del mouse per rotazione e distanza "
                                             "dell'Ultramano, cambio di oggetti e armi, e zoom fluido della mappa.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Rotazione Ultramano con rotellina",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Ruota direttamente con la rotellina del mouse gli oggetti tenuti con "
                                               "l'Ultramano.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Asse C di rotazione Ultramano",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "Tieni premuto C mentre scorri per ruotare gli oggetti tenuti attorno "
                                               "all'asse alternativo.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Sensibilità rotazione Ultramano",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "Quanto velocemente la rotellina del mouse ruota gli oggetti "
                                                   "tenuti.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Distanza Ultramano con rotellina",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Clic destro + rotellina del mouse allontana o avvicina gli oggetti "
                                                 "tenuti.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Sensibilità distanza Ultramano",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "Quanto velocemente la rotellina del mouse cambia la distanza "
                                                   "degli oggetti.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Selezione armi con rotellina",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Scorri la rotellina del mouse durante l'esplorazione libera per cambiare "
                                           "arma. Conferma con E.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Sensibilità rotellina armi",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Scatti di rotellina necessari per passare all'arma successiva.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Menu rapido con rotellina",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Scorri la rotellina del mouse per sfogliare gli oggetti mentre è aperto un "
                                         "menu di selezione rapida.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Sensibilità rotellina menu rapido",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Scatti di rotellina necessari per passare da un oggetto all'altro nei "
                                               "menu di selezione rapida.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Menu rapido con A / D",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Premi A / D per spostarti a sinistra e a destra nei menu di selezione rapida.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Zoom fluido della mappa",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Zoom fluido con inerzia sulla mappa del Purah Pad usando la rotellina del "
                                       "mouse.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Sensibilità zoom mappa",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "Quanto velocemente la rotellina del mouse ingrandisce la mappa.",
    [UI_MENU_STICK_SENS] = "Velocità telecamera con levetta",
    [UI_MENU_STICK_SENS_DESC] = "Moltiplica la velocità della telecamera della levetta destra del gioco, velocità "
                                "massima inclusa, per ognuna delle cinque sensibilità della telecamera del gioco. Il "
                                "mouse mantiene la propria impostazione.",
    [UI_BINDS_HELP] = "Seleziona una cella e premi A o Invio, poi il tasto, il pulsante del mouse o del controller. "
                      "Canc o X svuota una cella. Un tasto già usato viene spostato qui; un pulsante del controller "
                      "si scambia con quello che sostituisce.",
    [UI_BINDS_COL_KEY1] = "Tasto 1",
    [UI_BINDS_COL_KEY2] = "Tasto 2",
    [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Pulsanti",
    [UI_BINDS_GROUP_MOVE] = "Movimento",
    [UI_BINDS_GROUP_CAMERA] = "Telecamera",
    [UI_BINDS_PRESS_KEY] = "Premi un tasto o un pulsante del mouse per %s",
    [UI_BINDS_PRESS_PAD] = "Premi un pulsante del controller per %s",
    [UI_BINDS_CANCEL_HINT] = "Esc annulla, oppure attendi %d s",
    [UI_BINDS_TAKEN] = "%s è stato tolto da %s",
    [UI_BINDS_SWAPPED] = "%s scambiato con %s",
    [UI_BINDS_RESET] = "Ripristina tutti i pulsanti",
    [UI_BINDS_RESET_DESC] = "Torna ai tasti e ai pulsanti del controller predefiniti. La disposizione dei pulsanti "
                            "sopra torna a valere: i pulsanti del controller riassegnati restano dove li hai messi "
                            "fino a questo ripristino.",
    [UI_BIND_A] = "A",
    [UI_BIND_B] = "B",
    [UI_BIND_X] = "X",
    [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Pressione levetta sinistra",
    [UI_BIND_RCLICK] = "Pressione levetta destra",
    [UI_BIND_L] = "L",
    [UI_BIND_R] = "R",
    [UI_BIND_ZL] = "ZL",
    [UI_BIND_ZR] = "ZR",
    [UI_BIND_PLUS] = "Più",
    [UI_BIND_MINUS] = "Meno",
    [UI_BIND_LEFT] = "Croce sinistra",
    [UI_BIND_UP] = "Croce su",
    [UI_BIND_RIGHT] = "Croce destra",
    [UI_BIND_DOWN] = "Croce giù",
    [UI_BIND_LSTICK_LEFT] = "Vai a sinistra",
    [UI_BIND_LSTICK_UP] = "Avanti",
    [UI_BIND_LSTICK_RIGHT] = "Vai a destra",
    [UI_BIND_LSTICK_DOWN] = "Indietro",
    [UI_BIND_RSTICK_LEFT] = "Telecamera a sinistra",
    [UI_BIND_RSTICK_UP] = "Telecamera in alto",
    [UI_BIND_RSTICK_RIGHT] = "Telecamera a destra",
    [UI_BIND_RSTICK_DOWN] = "Telecamera in basso",
    [UI_BIND_DESC_A] = "Interagire, raccogliere, parlare.",
    [UI_BIND_DESC_B] = "Correre, annullare, tornare indietro.",
    [UI_BIND_DESC_X] = "Saltare.",
    [UI_BIND_DESC_Y] = "Attaccare.",
    [UI_BIND_DESC_LCLICK] = "Accovacciarsi.",
    [UI_BIND_DESC_RCLICK] = "Visuale in prima persona.",
    [UI_BIND_DESC_L] = "Abilità.",
    [UI_BIND_DESC_R] = "Lanciare un'arma.",
    [UI_BIND_DESC_ZL] = "Scudo, mirare un bersaglio.",
    [UI_BIND_DESC_ZR] = "Arco.",
    [UI_BIND_DESC_PLUS] = "Menu, inventario.",
    [UI_BIND_DESC_MINUS] = "Mappa.",
    [UI_BIND_DESC_DPAD] = "Selezione rapida.",
    [UI_BIND_DESC_MOVE] = "Muove Link come la levetta sinistra. Anche la levetta sinistra del controller funziona "
                          "sempre.",
    [UI_BIND_DESC_CAMERA] = "Gira la telecamera come la levetta destra. Anche il mouse e la levetta destra del "
                            "controller funzionano sempre.",
    [UI_BIND_SHAKE] = "Scuoti levetta telecamera",
    [UI_BIND_DESC_SHAKE] = "Muove per il gioco la levetta destra a sinistra e a destra: stacca una parte attaccata da "
                           "ciò che tiene l'Ultramano. Tenendo premuto il tasto continua a scuotere.",
    [UI_KEY_SPACE] = "Spazio",
    [UI_KEY_TAB] = "Tab",
    [UI_KEY_LSHIFT] = "Maiusc sinistro",
    [UI_KEY_LCTRL] = "Ctrl sinistro",
    [UI_KEY_UP] = "Freccia su",
    [UI_KEY_DOWN] = "Freccia giù",
    [UI_KEY_LEFT] = "Freccia sinistra",
    [UI_KEY_RIGHT] = "Freccia destra",
    [UI_KEY_MOUSE_L] = "Tasto sinistro",
    [UI_KEY_MOUSE_R] = "Tasto destro",
    [UI_KEY_MOUSE_M] = "Tasto centrale",
    [UI_KEY_MOUSE_X1] = "Mouse 4",
    [UI_KEY_MOUSE_X2] = "Mouse 5",
    [UI_KEY_ENTER] = "Invio",
    [UI_KEY_BACKSPACE] = "Backspace",
    [UI_KEY_RSHIFT] = "Maiusc destro",
    [UI_KEY_RCTRL] = "Ctrl destro",
    [UI_KEY_LALT] = "Alt",
    [UI_KEY_CAPSLOCK] = "Bloc Maiusc",
    [UI_KEY_INSERT] = "Ins",
    [UI_KEY_DELETE] = "Canc",
    [UI_KEY_HOME] = "Home",
    [UI_KEY_END] = "Fine",
    [UI_KEY_PAGEUP] = "Pag su",
    [UI_KEY_PAGEDOWN] = "Pag giù",
    [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Pulsante in basso",
    [UI_PAD_EAST] = "Pulsante a destra",
    [UI_PAD_WEST] = "Pulsante a sinistra",
    [UI_PAD_NORTH] = "Pulsante in alto",
    [UI_PAD_LSTICK] = "Levetta sinistra",
    [UI_PAD_RSTICK] = "Levetta destra",
    [UI_PAD_L] = "Dorsale sinistro",
    [UI_PAD_R] = "Dorsale destro",
    [UI_PAD_START] = "Start",
    [UI_PAD_BACK] = "Indietro",
    [UI_PAD_DPAD_LEFT] = "Croce sinistra",
    [UI_PAD_DPAD_UP] = "Croce su",
    [UI_PAD_DPAD_RIGHT] = "Croce destra",
    [UI_PAD_DPAD_DOWN] = "Croce giù",
    [UI_PAD_ZL] = "Grilletto sinistro",
    [UI_PAD_ZR] = "Grilletto destro",
    [UI_PAD_LPADDLE1] = "Pulsante posteriore sinistro",
    [UI_PAD_RPADDLE1] = "Pulsante posteriore destro",
    [UI_PAD_LPADDLE2] = "Pulsante posteriore sinistro 2",
    [UI_PAD_RPADDLE2] = "Pulsante posteriore destro 2",
    [UI_PAD_TOUCHPAD] = "Pressione touchpad",
    [UI_PAD_CROSS] = "Croce",
    [UI_PAD_CIRCLE] = "Cerchio",
    [UI_PAD_SQUARE] = "Quadrato",
    [UI_PAD_TRIANGLE] = "Triangolo",
    [UI_MENU_AMIIBO_DIR] = "Cartella amiibo",
    [UI_MENU_AMIIBO_OPEN] = "Apri",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Cartella predefinita",
    [UI_MENU_AMIIBO_REFRESH] = "Aggiorna",
    [UI_MENU_AMIIBO_PICK] = "Dump di amiibo (file .bin o .nfc da 540 byte):",
    [UI_MENU_AMIIBO_NO_DIR] = "Impossibile aprire la cartella %s",
    [UI_MENU_AMIIBO_READER] = "Lettore NFC",
    [UI_MENU_AMIIBO_STATE] = "Lettore:",
    [UI_MENU_AMIIBO_STATE_IDLE] = "pronto",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "il gioco attende un amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "amiibo sul lettore",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "il gioco sta leggendo l'amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "disattivato",
    [UI_MENU_AMIIBO_FILE] = "File scelto:",
    [UI_MENU_AMIIBO_NO_FILE] = "(nessun file scelto)",
    [UI_MENU_AMIIBO_TAP] = "Avvicina l'amiibo",
    [UI_MENU_AMIIBO_REMOVE] = "Allontana l'amiibo",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Allontana l'amiibo da solo dopo averlo avvicinato",
    [UI_MENU_AMIIBO_HOLD] = "Tempo sul lettore",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo sul lettore:",
    [UI_MENU_AMIIBO_NO_TAG] = "Nessun amiibo sul lettore.",
    [UI_MENU_AMIIBO_TAG_FILE] = "File: %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Personaggio %s, serie %02x, numero %04x, tipo %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID: %s",
    [UI_MENU_AMIIBO_READY] = "Pronto",
    [UI_MENU_AMIIBO_TAPPED] = "Avvicinato: %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "Non è un dump di amiibo (NTAG215 da 540 byte): %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo allontanato",
    [UI_MENU_AMIIBO_STATUS] = "Stato: %s",
    [UI_MENU_MENU_LANG] = "Lingua del menu",
    [UI_MENU_MENU_LANG_DESC] = "Lingua di questo menu e dell'indicatore prestazioni.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatica (da Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Mostra \"Sta giocando a TotK Recomp\" con il tempo di gioco nel tuo stato Discord "
                                 "mentre il gioco è in esecuzione. discord_app_id e discord_image in totk.ini "
                                 "scelgono l'applicazione.",
    [UI_MENU_GROUP_COMPANION] = "App complementari", [UI_MENU_CONTROL] = "Connessione per app di mappe",
    [UI_MENU_CONTROL_DESC] = "Permette a una mappa o a un'altra app su questo PC di seguire Link: può leggere dove si trova e in "
                             "che direzione guarda. Solo i programmi su questo PC possono connettersi, e non possono cambiare "
                             "nulla nel gioco. Altra porta: control in totk.ini.",
    [UI_MENU_CONTROL_ON] = "Sì, porta %s", [UI_MENU_CONTROL_LISTENING] = "in ascolto",
    [UI_MENU_CONTROL_BUSY] = "porta in uso",
    [UI_MENU_ADV_WARNING] = "Queste impostazioni servono per test e risoluzione dei problemi. Cambiale solo se sai "
                            "perché.",
    [UI_MENU_GROUP_SCHED] = "Pianificazione",
    [UI_MENU_GROUP_SHADERS] = "Shader e pipeline",
    [UI_MENU_GROUP_TEXMEM] = "Texture e memoria",
    [UI_MENU_GROUP_FIXES] = "Correzioni di rendering",
    [UI_MENU_GROUP_VULKAN] = "Vulkan",
    [UI_MENU_GROUP_DIAG] = "Diagnostica",
    [UI_MENU_ASYNC_PREEMPT] = "Prelazione dei core virtuali",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Permette a un thread del gioco di interromperne un altro sullo stesso core "
                                   "virtuale.",
    [UI_MENU_PREEMPT_OFF] = "No",
    [UI_MENU_PREEMPT_ON] = "Sì",
    [UI_MENU_PREEMPT_INHERIT] = "Solo ereditarietà",
    [UI_MENU_REPLAY_ASYNC] = "Preparazione fotogrammi GPU su thread proprio",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Prepara i fotogrammi per la GPU su un thread separato invece che sul thread del "
                                  "gioco. Aggiunge fino a un fotogramma di latenza.",
    [UI_MENU_REPLAY_WORKERS] = "Thread di preparazione GPU",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Registra i fotogrammi grandi per la GPU su più thread contemporaneamente. Aiuta "
                                    "quando la CPU limita i fotogrammi al secondo; richiede 8 o più processori "
                                    "logici. No registra su un solo thread.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "ora: %s",
    [UI_MENU_TIMER_1MS] = "Timer di Windows a 1 ms",
    [UI_MENU_TIMER_1MS_DESC] = "Porta la risoluzione del timer di sistema a 1 ms per un ritmo dei fotogrammi più "
                               "regolare.",
    [UI_MENU_SYNC_AHEAD] = "Un fotogramma avanti alla GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "Il gioco prepara il fotogramma successivo mentre la scheda video disegna ancora il precedente. Più fotogrammi al secondo, un fotogramma in più di ritardo dell'input.",
    [UI_MENU_HOST_CHECKPOINT] = "Cessione rapida del core",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "Un thread del gioco cede il suo core virtuale a uno più importante appena esce dal codice del port, non alla sua prossima chiamata di sistema.",
    [UI_MENU_PIPE_WAIT] = "Gestione dei draw in attesa",
    [UI_MENU_PIPE_WAIT_DESC] = "Predefinito mantiene la pianificazione attuale con un worker riservato ai draw in "
                               "attesa; Vecchio (draw) usa la pianificazione precedente.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Predefinito",
    [UI_MENU_PIPE_WAIT_DRAW] = "Vecchio (draw)",
    [UI_MENU_PIPE_SKIP] = "Draw saltati durante la creazione di una pipeline",
    [UI_MENU_PIPE_SKIP_DESC] = "Quali draw vengono scartati invece di attendere la loro pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Rigoroso",
    [UI_MENU_PIPE_SKIP_ANY] = "Qualsiasi",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Passate a schermo intero",
    [UI_MENU_LIB_PREBUILD] = "Precompilazione librerie di stadi",
    [UI_MENU_LIB_PREBUILD_DESC] = "Compila in anticipo in background le librerie di stadi degli shader.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Thread di precompilazione librerie",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Thread usati per la precompilazione; Automatico sceglie un numero in base "
                                          "alla CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Precompilazione pipeline",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Compila in anticipo le pipeline note.",
    [UI_MENU_PREWARM_XLATE] = "Preriscaldamento del traduttore",
    [UI_MENU_PREWARM_XLATE_DESC] = "Thread che traducono gli shader noti all'avvio; Automatico usa metà dei thread "
                                   "della CPU, al massimo 16.",
    [UI_MENU_GPL] = "Libreria di pipeline grafiche",
    [UI_MENU_GPL_DESC] = "Usa l'estensione Vulkan per le librerie di pipeline; disattivala se il driver non funziona "
                         "bene con essa.",
    [UI_MENU_ASTC] = "Decodifica texture ASTC",
    [UI_MENU_ASTC_DESC] = "Dove vengono decodificate le texture compresse ASTC.",
    [UI_MENU_ASTC_AUTO] = "Automatica",
    [UI_MENU_ASTC_GPU] = "Shader GPU",
    [UI_MENU_ASTC_NATIVE] = "Nativa",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "Modalità memoria GPU",
    [UI_MENU_MEMORY_DESC] = "Come la memoria del gioco viene condivisa con la GPU.",
    [UI_MENU_MEMORY_AUTO] = "Automatica",
    [UI_MENU_MEMORY_IMPORT] = "Importa",
    [UI_MENU_MEMORY_MIRROR] = "Specchio",
    [UI_MENU_MEMORY_VERIFY] = "Verifica",
    [UI_MENU_TEX_ALIAS] = "Alias delle texture",
    [UI_MENU_TEX_ALIAS_DESC] = "Una nuova texture creata sulla memoria di una texture attiva parte con quel contenuto "
                               "invece che vuota.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Limite memoria texture",
    [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Percentuale di memoria video oltre la quale le texture rilasciate dal gioco "
                                       "vengono scartate (tornano dall'archivio quando servono di nuovo). 0 le "
                                       "mantiene.",
    [UI_MENU_ASTC_BC] = "Comprimi ASTC in BC3",
    [UI_MENU_ASTC_BC_DESC] = "Con il decodificatore GPU: ricodifica le texture ASTC decodificate in BC3, un quarto "
                             "della memoria video. Per GPU con 4 GB o meno; le texture appaiono un po' più squadrate.",
    [UI_MENU_LOD_GUARD] = "Protezione LOD",
    [UI_MENU_LOD_GUARD_DESC] = "Evita che gli oggetti lampeggino nel posto sbagliato o che lo sfondo lontano appaia "
                               "piatto per un fotogramma, attendendo che il gioco finisca di riscrivere i dati del "
                               "livello di dettaglio prima che la GPU li legga.",
    [UI_MENU_FIX_C0] = "Correzione del buffer delle costanti",
    [UI_MENU_FIX_C0_DESC] = "Riempie il banco di costanti c0 riservato al driver (dimensioni di storage, dimensione "
                            "del dispatch, dimensione dei punti, istanza base) invece di leggere zeri.",
    [UI_MENU_FIX_ZERO] = "Azzera la nuova memoria GPU",
    [UI_MENU_FIX_ZERO_DESC] = "I nuovi pool di memoria GPU partono riempiti di zeri, come la memoria di Switch.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Particelle dopo DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "Con DLAA, polvere e altre particelle vengono disegnate sopra l'immagine già "
                                        "levigata da DLSS, come le disegna il gioco senza DLSS: le piccole particelle "
                                        "nella nebbia (sacrari) non spariscono più né lasciano scie. Nebbia e nuvole "
                                        "passano ancora per DLSS, così i bordi lontani contro il cielo restano "
                                        "puliti. No: DLSS elabora anche le particelle, come prima. Solo in modalità "
                                        "DLAA; le modalità DLSS con upscaling le elaborano sempre. Si applica subito.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Esposizione DLSS fissa",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS prende la luminosità dell'immagine del gioco così com'è invece di "
                                         "stimare l'esposizione da ogni fotogramma: nelle scene buie (il Sottosuolo) "
                                         "le ampie zone nella nebbia non diventano più scure o chiare per un "
                                         "fotogramma mentre la telecamera si muove. No: DLSS stima l'esposizione da "
                                         "sé, come prima. Si applica subito.",
    [UI_MENU_BIND_SKIP] = "Salta i binding ripetuti",
    [UI_MENU_BIND_SKIP_DESC] = "Ottimizzazione: salta i binding che non sono cambiati.",
    [UI_MENU_SHADER_MEMO] = "Memo degli shader",
    [UI_MENU_SHADER_MEMO_DESC] = "Ottimizzazione: ricorda le ricerche degli shader.",
    [UI_MENU_PIPE_MEMO] = "Memo delle pipeline",
    [UI_MENU_PIPE_MEMO_DESC] = "Ottimizzazione: riusa la pipeline del draw precedente quando il suo stato si ripete.",
    [UI_MENU_TEX_MEMO] = "Memo dei binding delle texture",
    [UI_MENU_TEX_MEMO_DESC] = "Ottimizzazione: ricorda i descrittori delle texture tra i draw.",
    [UI_MENU_DESC_TEMPLATE] = "Modelli di descrittori",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Ottimizzazione: aggiorna i descrittori in blocco.",
    [UI_MENU_PUSH_SKIP] = "Salta le push constant ripetute",
    [UI_MENU_PUSH_SKIP_DESC] = "Ottimizzazione: salta le push constant che non sono cambiate.",
    [UI_MENU_SPLIT_DRAWS] = "Invio anticipato alla GPU",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Invia il lavoro GPU a parti ogni N draw tra le passate perché la GPU inizi prima; 0 "
                                 "lo disattiva.",
    [UI_MENU_VK_VALIDATION] = "Livello di convalida",
    [UI_MENU_VK_VALIDATION_DESC] = "Controlla ogni chiamata Vulkan e rallenta molto il gioco.",
    [UI_MENU_VK_VALIDATION_MISSING] = "Il livello di convalida non è installato.",
    [UI_MENU_VK_DYN_VERTEX] = "Stato dei vertici dinamico",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Forza l'input dei vertici dinamico attivo o disattivo; il valore predefinito "
                                   "dipende dalla GPU.",
    [UI_MENU_VK_DYN_A2C] = "Alpha to coverage dinamico",
    [UI_MENU_VK_DYN_A2C_DESC] = "Forza l'alpha to coverage dinamico attivo o disattivo. Predefinito: disattivo con il "
                                "driver AMD per RDNA 2 e precedenti, che con esso disegna i personaggi neri, attivo "
                                "altrove.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Fissa la dimensione dei subgroup",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Fissa la dimensione dei subgroup degli shader.",
    [UI_MENU_TRACE] = "Registro prestazioni",
    [UI_MENU_TRACE_DESC] = "Scrive i tempi dei fotogrammi in un file.",
    [UI_MENU_FLIGHT] = "Scatola nera",
    [UI_MENU_FLIGHT_DESC] = "Mantiene una breve cronologia e la salva quando un fotogramma si blocca.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Soglia di blocco (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Tempo del fotogramma che conta come blocco.",
    [UI_MENU_PASS_CRUMBS] = "Marcatori passate GPU",
    [UI_MENU_PASS_CRUMBS_DESC] = "Dopo un crash della GPU, il log indica la passata di rendering in corso. "
                                 "Automatico: solo AMD. Sì: anche NVIDIA, con un piccolo costo.",
    [UI_MENU_INPUT_RECORD] = "Registrazione degli input",
    [UI_MENU_INPUT_RECORD_DESC] = "Scrive i tuoi input in un file per le segnalazioni di bug.",
    [UI_MENU_OPEN_LOG] = "Apri cartella dei log",
    [UI_MENU_OPEN_LOG_DESC] = "Mostra la cartella con i file di log.",
    [UI_MENU_COPY_INFO] = "Copia info di sistema",
    [UI_MENU_COPY_INFO_DESC] = "Copia negli appunti GPU, driver, CPU, RAM e impostazioni modificate.",
    [UI_MENU_COPY_INFO_DONE] = "Copiato",
    [UI_MENU_ACTION_FAILED] = "non ha funzionato",
    [UI_MENU_RESET] = "Ripristina tutte le impostazioni",
    [UI_MENU_RESET_DESC] = "Vale per tutte le schede.",
    [UI_MENU_RESET_CONFIRM] = "Ripristinare ogni impostazione al valore predefinito?",
    [UI_MENU_RESET_YES] = "Ripristina",
    [UI_MENU_RESET_NO] = "Annulla",
    [UI_MENU_OV_FPS] = "%.0f FPS",
    [UI_MENU_OV_FRAME_MS] = "%.1f ms",
    [UI_MENU_OV_GAME_PCT] = "gioco %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "FPS",
    [UI_MENU_OV_FRAME_LABEL] = "Fotogramma",
    [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% min %.0f",
    [UI_MENU_OV_LOW01] = "0,1%% min %.0f",
    [UI_MENU_OV_GPU] = "GPU",
    [UI_MENU_OV_CPU] = "CPU",
    [UI_MENU_OV_RAM] = "RAM",
    [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperatura",
    [UI_MENU_OV_POWER] = "Potenza",
    [UI_MENU_OV_CLOCK] = "Frequenza",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "Preparazione fotogrammi GPU",
    [UI_MENU_OV_GPU_TIME] = "GPU occupata per fotogramma",
    [UI_MENU_OV_PIPE_WAIT] = "Attese pipeline",
    [UI_MENU_OV_SHADER_WAIT] = "Attese shader",
    [UI_MENU_OV_TEX_UPLOADS] = "Caricamenti texture",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%",
    [UI_MENU_OV_FMT_TEMP] = "%.0f °C",
    [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz",
    [UI_MENU_OV_FMT_GB] = "%.1f GB",
    [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "gioco %.1f GB",
    [UI_MENU_OV_FMT_MS] = "%.2f ms",
    [UI_MENU_OV_PER_FRAME] = "%.1f per fotogramma",
    [UI_MENU_OV_WINDOW] = "Finestra",
    [UI_MENU_OV_OUTPUT] = "Immagine del gioco",
    [UI_MENU_OV_SCENE] = "Scena 3D",
    [UI_MENU_OV_UPSCALER] = "Upscaler 3D",
    [UI_MENU_OV_SCALING] = "Ridimensionamento",
    [UI_MENU_OV_LIMIT] = "Limite fotogrammi",
    [UI_MENU_OV_PRESENT] = "Presentazione",
    [UI_MENU_OV_SHOWN] = "Mostrati",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, nitidezza %d%%",
    [UI_MENU_OV_SCALE_NONE] = "nessuno (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilineare",
    [UI_MENU_OV_SCALE_DOWN] = "bilineare (FSR solo ingrandisce)",
    [UI_MENU_TAB_CHEATS] = "Trucchi",
    [UI_MENU_CHEATS_NONE] = "Nessun trucco per questa versione del gioco. I trucchi di una mod sono un file di "
                            "trucchi Atmosphère nella sua cartella cheats, con il nome della build del gioco: "
                            "mods\\<mod>\\cheats\\%s. Riavvia il gioco per leggerli. Per i trucchi che cambiano il "
                            "codice del gioco, il gioco si ricostruisce all'avvio (qualche minuto).",
    [UI_MENU_CHEATS_MOD] = "%s: %d trucchi",
    [UI_MENU_CHEAT_CODE_DESC] = "Cambia il codice del gioco. Si attiva subito.",
    [UI_MENU_CHEAT_KEY_DESC] = "Cambia il codice del gioco mentre tieni premuto %s. Si attiva subito.",
    [UI_MENU_CHEAT_DATA_DESC] = "Scrive nella memoria del gioco a ogni fotogramma finché è attivo.",
    [UI_MENU_CHEAT_MASTER] = "sempre attivo",
    [UI_MENU_CHEAT_MASTER_DESC] = "Il codice master del file: è sempre attivo.",
    [UI_MENU_CHEAT_RESTORE] = "non serve",
    [UI_MENU_CHEAT_RESTORE_DESC] = "Riscrive solo il codice originale del gioco. Disattivare un trucco lo fa già.",
    [UI_MENU_CHEAT_REBUILD] = "dopo la ricostruzione",
    [UI_MENU_CHEAT_REBUILD_DESC] = "Questo trucco cambia il codice del gioco ed è nuovo o modificato da quando il "
                                   "gioco è stato costruito. Il gioco lo integra al prossimo avvio (qualche minuto), "
                                   "oppure usa Ricostruisci il gioco ora.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "non supportato",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "Questo trucco non può essere usato con questa versione del gioco:",
    [UI_MENU_CHEATS_REBUILD] = "Ricostruisci il gioco ora",
    [UI_MENU_CHEATS_REBUILD_DESC] = "Alcuni trucchi cambiano il codice del gioco e non vi sono integrati: sono nuovi "
                                    "o modificati, oppure la loro ultima ricostruzione è fallita o è stata annullata. "
                                    "Chiude il gioco; l'installazione li integra (qualche minuto) e riavvia il gioco. "
                                    "I progressi dall'ultimo salvataggio vanno persi.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "Questa mod modifica il codice del gioco (exefs) in un modo che il port non "
                                       "può applicare, quindi l'intera mod resta disattivata. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Le sue patch del codice (exefs) sono fatte per un'altra versione del gioco.",
    [UI_MENU_MODS_EXEFS_ON] = "Patch del codice in uso: %d file.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Patch del codice in uso: %d file. Sostituiscono la patch %s del port, che "
                                      "resta disattivata finché questa mod è attiva.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Il suo codice di gioco (%s) non viene caricato: il resto della mod viene usato. "
                                  "Disattiva la mod se il gioco si comporta in modo strano.",
    [UI_MENU_MODS_PLUGIN_ON] = "Il suo plugin è attivo: %d hook nel codice del gioco.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Il suo plugin %s non può funzionare nel port: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "L'intera mod resta disattivata. Il suo interruttore \"Usa ... senza il suo "
                                      "codice\" qui sotto ne usa il resto.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Il suo plugin questa volta resta disattivato: si è avviato in modo diverso dalla "
                                "build (%s). Il gioco lo ricostruisce al prossimo avvio.",
    [UI_MENU_MODS_WITHOUT_CODE] = "Usa %s senza il suo codice",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "La mod qui sopra porta codice che il port non può eseguire: il proprio codice "
                                       "di gioco (un plugin subsdk o un main sostituito) o patch del codice (exefs) "
                                       "che il port non può applicare. No: l'intera mod resta disattivata. Sì: quel "
                                       "codice viene escluso e il resto della mod viene usato: i suoi file RomFS, i "
                                       "trucchi e le patch del codice che funzionano. I suoi file potrebbero "
                                       "aspettarsi il codice mancante; disattivala di nuovo se il gioco si comporta "
                                       "in modo strano. Si applica al prossimo avvio.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "Attivo per ogni mod: mods_without_code = 1 in totk.ini.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u dei suoi file di patch del codice (exefs) non possono essere applicati e "
                                   "vengono esclusi: il resto della mod viene usato. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u dei suoi file sostituiscono quelli di %s, che è più in basso nell'elenco.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u byte delle sue modifiche ai dati del gioco provengono da %s, che è più in "
                                     "alto nell'elenco.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u byte delle sue modifiche ai dati del gioco sostituiscono quelle di %s, che è "
                                    "più in basso nell'elenco.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u dei suoi punti di patch del codice sono sostituiti da %s, che è più in alto "
                                     "nell'elenco.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "Sostituisce %u punti di patch del codice di %s, che è più in basso nell'elenco.",
    // The loading window (loadwin_win.c)
    [UI_LW_STAGE_START] = "Preparazione",
    [UI_LW_STAGE_GPU] = "Avvio della grafica",
    [UI_LW_STAGE_FILES] = "Preparazione dei file di gioco",
    [UI_LW_STAGE_SHADERS] = "Caricamento degli shader",
    [UI_LW_STAGE_PIPELINES] = "Creazione delle pipeline",
    [UI_LW_STAGE_GAME] = "Avvio del gioco",
    [UI_LW_FAILED] = "Il gioco si è fermato",
    [UI_LW_FAILED_HINT] = "Il registro qui sotto ne indica il motivo. Copialo per una segnalazione di bug, poi chiudi questa "
                          "finestra.",
    [UI_LW_VERSION] = "v%s · gioco %s",
    [UI_LW_COUNT] = "%s di %s",
    [UI_LW_LEFT_ITEMS] = "ne mancano %s",
    [UI_LW_LEFT_SEC] = "mancano circa %d s",
    [UI_LW_LEFT_MIN] = "mancano circa %d min",
    [UI_LW_LEFT_FEW] = "mancano pochi secondi",
    [UI_LW_ALSO] = "Inoltre: %s",
    [UI_LW_GAME_SEC] = "Il gioco parte tra circa %d s",
    [UI_LW_GAME_MIN] = "Il gioco parte tra circa %d min",
    [UI_LW_GAME_SOON] = "Il gioco parte a momenti",
    [UI_LW_ELAPSED] = "Trascorso %d:%02d",
    [UI_LW_DETAILS] = "Dettagli",
    [UI_LW_HIDE] = "Nascondi dettagli",
    [UI_LW_COPY] = "Copia registro",
    [UI_LW_COPIED] = "Copiato",
    [UI_LW_CLOSE] = "Chiudi ed esci dal gioco",
    [UI_LW_THOUSANDS] = ".",
    [UI_MENU_GROUP_WINDOW] = "Finestra e schermo",
    [UI_MENU_GROUP_FRAMERATE] = "Frequenza fotogrammi",
    [UI_MENU_GROUP_CAMERA] = "Telecamera",
    [UI_MENU_GROUP_WORLD] = "Qualità del mondo e ombre",
    [UI_MENU_MONITOR_HINT] = "Il tuo schermo: %d × %d",
    [UI_MENU_REFRESH_HINT] = "Il tuo schermo è a %.0f Hz. I limiti che la dividono esattamente sono più fluidi (o qualsiasi limite con FreeSync / G-Sync).",
    [UI_MENU_RENDER_SIZE_HINT] = "Risoluzione rendering 3D attuale: %u × %u.",
    [UI_MENU_GROUP_SYSTEM] = "Lingua e sistema",
    [UI_MENU_GROUP_PORT_FEATURES] = "Funzioni del port",
    [UI_MENU_GROUP_PROFILES_UPDATES] = "Profili e aggiornamenti",
    [UI_MENU_GROUP_GAMEPAD] = "Controller",
    [UI_MENU_GROUP_KBM] = "Tastiera e mouse",
    [UI_MENU_GROUP_HIGHFPS] = "Correzioni per alto FPS",
    [UI_MENU_SEARCH_HINT] = "Cerca impostazioni, mod, trucchi...",
    [UI_MENU_SEARCH_ALL] = "Tutto",
    [UI_MENU_SEARCH_TAB] = "Sezione",
    [UI_MENU_SEARCH_NONE] = "Nessuna impostazione trovata.",
    [UI_MENU_SEARCH_AMIIBO_JUMP] = "Apri sezione Amiibo",
    [UI_MENU_RESET_TAB] = "Ripristina sezione",
    [UI_MENU_RESET_TAB_CONFIRM] = "Ripristinare tutte le impostazioni di questa sezione ai valori predefiniti?",
    [UI_CONFIG_PLAY] = "Gioca",
    [UI_CONFIG_CLOSE] = "Chiudi",
    [UI_CONFIG_RETRY] = "Riprova",
    [UI_CONFIG_DISCARD] = "Scarta modifiche",
    [UI_MENU_MODS_TKMM_TIP] = "Consiglio: per unire mod RomFS in conflitto si consiglia TKMM.",
    [UI_MENU_MODS_TKMM_CONFLICT] = "Conflitti RomFS rilevati (%d coppie). Vince la mod più in alto. Usa TKMM per unirle senza perdite.",
    [UI_MENU_MODS_ADD_ZIP] = "+ Da .zip",
    [UI_MENU_MODS_ADD_FOLDER] = "+ Cartella",
    [UI_MENU_MODS_REFRESH] = "Aggiorna",
    [UI_MENU_MODS_DELETE] = "Elimina",
    [UI_MENU_MODS_DELETE_CONFIRM] = "Eliminare la mod \"%s\" dalla cartella mods?",
    [UI_MENU_MODS_OVERWRITE_CONFIRM] = "Sostituire le cartelle mod esistenti: %s?",
    [UI_MENU_MODS_INSTALLING] = "Installazione mod...",
    [UI_MENU_MODS_INSTALL_OK] = "%d mod installata/e.",
    [UI_MENU_MODS_INSTALL_RESTART] = "%d mod installata/e. Riavvia per applicare.",
    [UI_MENU_MODS_ERR_ARCHIVE] = "Formato archivio non supportato. Estrai o ricomprimi come .zip.",
    [UI_MENU_MODS_ERR_TKMM] = "Sembra un pacchetto TKMM/BCML. Uniscilo ed esportalo prima con TKMM.",
    [UI_MENU_MODS_ERR_EMPTY] = "Nessuna cartella mod (romfs, exefs o cheats) trovata.",
    [UI_MENU_MODS_ERR_UNSAFE] = "L’archivio contiene percorsi non sicuri o supera i limiti.",
    [UI_MENU_MODS_ERR_FAILED] = "Installazione mod non riuscita.",
    [UI_MENU_MODS_MOVE_LOCKED] = "Riordinamento disattivato durante la ricerca.",
    [UI_MENU_SEARCH_TITLE] = "Cerca",
    [UI_MENU_OSK_SPACE] = "Spazio",
    [UI_MENU_OSK_DELETE] = "Cancella",
    [UI_MENU_OSK_CLEAR] = "Svuota",
    [UI_MENU_OSK_CANCEL] = "Annulla",
    [UI_MENU_OSK_OK] = "OK",
    [UI_MENU_OSK_HINT] = "%s: scrivi   %s: cancella   %s: OK",
    [UI_MENU_PAD_HINT] = "%s/%s: Sezione   %s: Cerca   %s: Tutto/Sezione",
    [UI_MENU_CHEATS_ADD_TXT] = "+ Carica .txt",
    [UI_MENU_CHEATS_INSTALL_OK] = "Trucco aggiunto in mods/%s. Riavvia per applicare.",
    [UI_MENU_MODS_ADD] = "+ Aggiungi mod",
    [UI_MENU_MODS_GAMEBANANA] = "GameBanana",
    [UI_MENU_MODS_GAMEBANANA_DESC] = "Esplora le mod di Tears of the Kingdom su GameBanana (browser).",
    [UI_MENU_MODS_TKMM] = "TKMM",
    [UI_MENU_MODS_TKMM_DESC] = "Tears of the Kingdom Mod Manager per unire mod RomFS in conflitto (browser).",
    [UI_MENU_GROUP_MODS_ADV] = "Mod e codice",
    [UI_MENU_MODS_REBUILD] = "Ricompila mod automaticamente",
    [UI_MENU_MODS_REBUILD_DESC] = "Apri automaticamente la ricompilazione quando mod o trucchi di codice cambiano.",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL] = "Disattiva codice nelle mod",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC] = "Salta patch ExeFS e plugin in tutte le mod (solo RomFS).",
    [UI_MENU_TEX_HEAP_EXTRA] = "Memoria extra texture",
    [UI_MENU_TEX_HEAP_EXTRA_DESC] = "Memoria extra riservata per pacchetti texture HD (MiB).",
    [UI_MENU_AUDIO_PREFILL] = "Buffer audio",
    [UI_MENU_AUDIO_PREFILL_DESC] = "Riempimento iniziale del buffer audio in millisecondi.",
    [UI_MENU_PAD_BACKGROUND] = "Controller in background",
    [UI_MENU_PAD_BACKGROUND_DESC] = "Leggi il controller anche senza focus finestra. Auto si disattiva su Steam.",
    [UI_MENU_PCORE] = "Preferisci P-core",
    [UI_MENU_PCORE_DESC] = "Mantieni i thread principali sui core ad alte prestazioni.",
    [UI_MENU_CONSOLE] = "Mostra console",
    [UI_MENU_CONSOLE_DESC] = "Mostra la console dei log su Windows al posto della finestra di caricamento.",
    [UI_MENU_ADDR_REPORT] = "Mappa indirizzi GPU",
    [UI_MENU_ADDR_REPORT_DESC] = "Traccia gli indirizzi GPU per diagnosticare crash device lost (-4).",
    [UI_LW_REPORT] = "Salva report (.zip)",
    [UI_LW_REPORT_SAVED] = "Report salvato",
    [UI_LW_OLD_ADRENO_DRIVER] = "Il driver grafico di questo PC Snapdragon è troppo vecchio: l'immagine può essere errata e lo schermo può bloccarsi. Installa il driver grafico Qualcomm 31.0.121.0 o successivo.\n\nPer nascondere questo messaggio, imposta adreno_driver_warning = 0 in totk.ini.",
    [UI_MENU_BUG_REPORT] = "Salva report (.zip)",
    [UI_MENU_BUG_REPORT_DESC] = "Raccoglie log, totk.ini, versione, hardware e nomi delle mod in logs/ senza salvataggi o chiavi.",
    [UI_MENU_BUG_REPORT_DONE] = "Salvato",
    [UI_CRASH_MODS_NOTE] = "(%d mod attiva/e — prova a disattivarle in totk-config → Mod.)",
    [UI_CRASH_DEVICE_LOST_HEAD] = "Dispositivo GPU perso (-4)",
    [UI_CRASH_DEVICE_LOST_ADVICE] = "Aggiorna i driver GPU, chiudi OBS (o usa cattura finestra) e disattiva overlay e overclock.",
    [UI_CRASH_VRAM_OOM_HEAD] = "Memoria video esaurita (-2)",
    [UI_CRASH_VRAM_OOM_ADVICE] = "Attiva \"Comprimi ASTC in BC3\" (astc_bc = 1) in totk-config → Avanzate, riduci risoluzione/ombre e disattiva texture pack pesanti.",
    [UI_CRASH_RAM_OOM_HEAD] = "Memoria esaurita",
    [UI_CRASH_RAM_OOM_ADVICE] = "Chiudi altri programmi e imposta il file di paging di Windows su Automatico o 16 GB+.",
    [UI_CRASH_GPU_DRIVER_HEAD] = "Crash nel driver GPU",
    [UI_CRASH_GPU_DRIVER_ADVICE] = "Aggiorna il driver GPU, elimina shader-cache e pipeline-cache e disattiva overlay Vulkan.",
    [UI_CRASH_NO_VULKAN_HEAD] = "Errore di avvio grafica",
    [UI_CRASH_NO_VULKAN_ADVICE] = "Nessun dispositivo Vulkan 1.3 utilizzabile. Aggiorna i driver e controlla la GPU in totk-config → Schermo.",
    [UI_CRASH_GAME_FILES_HEAD] = "File di gioco mancanti o danneggiati",
    [UI_CRASH_GAME_FILES_ADVICE] = "Ricostruisci il gioco con TotK-Setup da un dump pulito.",
    [UI_CRASH_MODS_HEAD] = "Errore mod o plugin",
    [UI_CRASH_MODS_ADVICE] = "Controlla totk-config → Mod e unisci le mod RomFS in conflitto con TKMM.",
    [UI_CRASH_PROFILE_BUSY_HEAD] = "Profilo già in uso",
    [UI_CRASH_PROFILE_BUSY_ADVICE] = "Chiudi l'altra finestra di totk.exe o scegli un altro profilo.",
    [UI_CRASH_SAVE_ACCESS_HEAD] = "Impossibile salvare",
    [UI_CRASH_SAVE_ACCESS_ADVICE] = "Controlla lo spazio su disco, sposta il gioco fuori da OneDrive/Program Files ed escludilo dall'antivirus.",
    [UI_CRASH_CPU_HEAD] = "Istruzioni CPU non supportate",
    [UI_CRASH_CPU_ADVICE] = "Ricostruisci il gioco con TotK-Setup su questo PC.",
    [UI_CRASH_INTERNAL_HEAD] = "TotK Recomp si è fermato",
    [UI_CRASH_INTERNAL_ADVICE] = "I salvataggi sono al sicuro. Premi \"Salva report (.zip)\" e allegalo a una issue su GitHub.",
