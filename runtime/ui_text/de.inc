// German UI strings included into text_de[] in runtime/ui_text.c.
    SWKBD("Texteingabe", "Gib einen Namen ein", "Pferd", "OK", "Abbrechen", "Controller: A = OK, B = Abbrechen"),

    [UI_MENU_TITLE] = "Einstellungen",
    [UI_MENU_TAB_SCREEN] = "Bild",
    [UI_MENU_TAB_GAME] = "Spiel",
    [UI_MENU_TAB_MODS] = "Mods",
    [UI_MENU_TAB_SOUND] = "Ton",
    [UI_MENU_TAB_CONTROLS] = "Steuerung",
    [UI_MENU_TAB_AMIIBO] = "Amiibo",
    [UI_MENU_TAB_ADVANCED] = "Erweitert",
    [UI_MENU_CONTINUE] = "Weiter",
    [UI_MENU_QUIT] = "Spiel beenden",
    [UI_MENU_ON] = "Ein",
    [UI_MENU_OFF] = "Aus",
    [UI_MENU_AUTO] = "Automatisch",
    [UI_MENU_DEFAULT_MARK] = "Standard",
    [UI_MENU_AFTER_RESTART] = "nach Neustart",
    [UI_MENU_SET_BY_ENV] = "durch Umgebungsvariable gesetzt",
    [UI_MENU_SAVE_FAILED] = "Einstellungen konnten nicht gespeichert werden",
    [UI_MENU_VERSION] = "TotK Recomp %s, Spiel %s",
    [UI_MENU_UPDATES] = "Updates",
    [UI_MENU_UPDATE_DESC] = "Nach einer neuen Version von TotK Recomp suchen und den Update-Kanal wählen.",
    [UI_MENU_UPDATE_CHECK] = "Nach Updates suchen",
    [UI_MENU_UPDATE_STABLE] = "Stabil",
    [UI_MENU_UPDATE_PREVIEW] = "Vorschau",
    [UI_MENU_UPDATE_CHECKING] = "Suche nach Updates...",
    [UI_MENU_UPDATE_CURRENT] = "Die Version ist aktuell.",
    [UI_MENU_UPDATE_AVAILABLE] = "Update verfügbar: %s",
    [UI_MENU_UPDATE_FAILED] = "Update fehlgeschlagen. Prüfe die Verbindung und versuche es erneut.",
    [UI_MENU_UPDATE_INSTALL] = "Aktualisieren",
    [UI_MENU_UPDATE_WARNING] = "Speichere zuerst deinen Spielstand. Nach dem Download wird das Spiel geschlossen.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Download läuft...",
    [UI_MENU_UPDATE_NOTES] = "Neuerungen",
    [UI_MENU_FULLSCREEN] = "Vollbild",
    [UI_MENU_FULLSCREEN_DESC] = "Das Spiel füllt den Bildschirm; F11 schaltet um.",
    [UI_MENU_WINDOW_SIZE] = "Fenstergröße",
    [UI_MENU_WINDOW_SIZE_DESC] = "Größe des Spielfensters außerhalb des Vollbilds.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Eigene",
    [UI_MENU_PRESENT] = "Bildausgabe",
    [UI_MENU_PRESENT_DESC] = "Wie fertige Bilder auf den Bildschirm gelangen.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox",
    [UI_MENU_PRESENT_VSYNC] = "VSync",
    [UI_MENU_PRESENT_IMMEDIATE] = "Sofort",
    [UI_MENU_PRESENT_IN_USE] = "aktiv: %s",
    [UI_MENU_GPU] = "Grafikkarte",
    [UI_MENU_GPU_DESC] = "Das Vulkan-Gerät, das das Spiel zeichnet.",
    [UI_MENU_GPU_AUTO] = "Automatisch",
    [UI_MENU_PERF_OVERLAY] = "Leistungsanzeige",
    [UI_MENU_PERF_OVERLAY_DESC] = "Bildrate oben rechts. Voll zeigt zusätzlich Bildzeiten mit Grafik, CPU-, GPU- und "
                                  "Speicherlast, Temperaturen und die Wartezeiten des Render-Threads. F10 wechselt "
                                  "die Modi.",
    [UI_MENU_PERF_OFF] = "Aus",
    [UI_MENU_PERF_FPS] = "FPS",
    [UI_MENU_PERF_FULL] = "Voll",
    [UI_PERF_LINE_FPS] = "%.0f FPS",
    [UI_PERF_LINE_FPS_GEN] = "%.0f FPS gezeichnet, %.0f angezeigt",
    [UI_MENU_GRAPHICS] = "Bild",
    [UI_MENU_OUTPUT_RES] = "Spielauflösung",
    [UI_MENU_OUTPUT_RES_DESC] = "Die Größe, in der das Spiel Bild und Oberfläche zeichnet. Über 1920 x 1080 braucht "
                                "das Spiel mehr Videospeicher und GPU-Zeit. Ein breiteres Format (21:9) erweitert das "
                                "Sichtfeld der Kamera und rückt das HUD in die Bildschirmecken; ein höheres (16:10, "
                                "Steam Deck) rückt es an den oberen und unteren Rand.",
    [UI_MENU_HUD_WIDTH] = "HUD-Breite",
    [UI_MENU_HUD_WIDTH_DESC] = "Auf einem Bildschirm breiter als 16:9: wie weit linke und rechte Seite des HUD "
                               "auseinanderliegen. Volle Breite rückt sie an die Bildschirmränder; 21:9 oder 16:9 "
                               "hält das HUD in der Mitte des Bildschirms in diesem Format. Ein fehlendes Layout wird "
                               "im Hintergrund erstellt und nach einem Neustart verwendet.",
    [UI_MENU_HUD_WIDTH_FULL] = "Volle Breite",
    [UI_MENU_RENDER_SCALE] = "3D-Renderskalierung",
    [UI_MENU_RENDER_SCALE_DESC] = "Größe der 3D-Szene im Verhältnis zur Spielauflösung; das FSR des Spiels skaliert "
                                  "sie auf diese Größe. Über 100 % glättet Kanten (Supersampling), kostet aber viel "
                                  "GPU-Leistung.",
    [UI_MENU_RENDER_SCALE_GAME] = "Spiel (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Dynamische Auflösung",
    [UI_MENU_DYNAMIC_RES_DESC] = "Lässt das Spiel die 3D-Szene verkleinern (auf 90 oder 80 %). Es entscheidet nach "
                                 "einer für die Switch gemachten Schätzung, die deine GPU nicht berücksichtigt, daher "
                                 "sinkt sie bei weiten Szenen selbst auf einem schnellen PC. Aus behält die "
                                 "Renderskalierung.",
    [UI_MENU_UPSCALER] = "Skalierung auf das Fenster",
    [UI_MENU_UPSCALER_DESC] = "Wie das Bild skaliert wird, wenn das Fenster größer als die Spielauflösung ist. FSR "
                              "hält Kanten und Details schärfer als bilinear.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1",
    [UI_MENU_UPSCALER_BILINEAR] = "Bilinear",
    [UI_MENU_ASPECT] = "Bildformat",
    [UI_MENU_ASPECT_DESC] = "Wenn das Fensterformat vom Format der Spielauflösung abweicht (ein 16:9-Bild auf einem "
                            "21:9-Bildschirm): Format mit schwarzen Balken beibehalten oder über das Fenster strecken.",
    [UI_MENU_ASPECT_FIT] = "Schwarze Balken",
    [UI_MENU_ASPECT_STRETCH] = "Strecken",
    [UI_MENU_MOVIE_ASPECT] = "Videoformat",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Wenn die Spielauflösung nicht 16:9 ist: das eigene Format der "
                                  "Zwischensequenz-Videos mit schwarzen Balken beibehalten oder sie über das ganze "
                                  "Bild strecken. Wirkt ab dem nächsten Video.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Schwarze Balken",
    [UI_MENU_MOVIE_ASPECT_STRETCH] = "Strecken",
    [UI_MENU_FOV] = "Sichtfeld",
    [UI_MENU_FOV_DESC] = "Wie viel von der Welt die Kamera zeigt, in Prozent des Spielwerts. Nur Spielversion 1.4.3.",
    [UI_MENU_VERT_PLUS] = "16:9-Breite behalten",
    [UI_MENU_VERT_PLUS_DESC] = "Auf Bildschirmen, die schmaler als 16:9 sind (Steam Deck, 16:10, 4:3), zeigt die Kamera dieselbe Breite der Welt wie bei 16:9 und mehr darüber und darunter. Bei 16:9 oder breiter ohne Wirkung.",
    [UI_MENU_SHADOW_RES] = "Größe der Schattenkarte",
    [UI_MENU_SHADOW_RES_DESC] = "Größe der Schattenkarte der Sonne. Die Größe des Spiels ändert sich mit der Ansicht, "
                                "bis etwa 400 nahe am Boden, daher wirken Blätterschatten klotzig und springen; eine "
                                "feste Größe hält sie ruhig und schärfer. Über 1024 kosten die Schatten mehr GPU-Zeit "
                                "und Videospeicher.",
    [UI_MENU_SHADOW_RES_GAME] = "Spiel (wechselnd)",
    [UI_MENU_ANISO] = "Texturfilterung",
    [UI_MENU_ANISO_DESC] = "Anisotrope Filterung der Oberflächentexturen: Boden, Wege und Wände bleiben im flachen "
                           "Winkel bis in die Ferne scharf statt zu verschwimmen. Spiel: die Stufe, die das Spiel "
                           "anfordert, wie auf der Switch.",
    [UI_MENU_ANISO_GAME] = "Spiel",
    [UI_MENU_LOD_STEADY] = "Konstante Details unter Last",
    [UI_MENU_LOD_STEADY_DESC] = "Überspringt die Vorkehrung des Spiels, Modell- und Texturdetails zu senken, wenn die "
                                "Bildrate fällt, wie es der Emulator-Mod Disable LOD Quality Reduction tut. "
                                "Spielversionen 1.1.0, 1.2.1 und 1.4.3. Auf schwachen PCs ausgeschaltet lassen: Dort hält "
                                "diese Absenkung die Bildrate oben.",
    [UI_MENU_SHARPNESS] = "FSR-Schärfe",
    [UI_MENU_SHARPNESS_DESC] = "Nachschärfen nach der FSR-Skalierung; 0 schaltet es aus.",
    [UI_MENU_COLOR] = "Farbe",
    [UI_MENU_COLOR_PRESET] = "Farbprofil",
    [UI_MENU_COLOR_PRESET_DESC] = "Setzt die vier Werte darunter. Lebendig: mehr Kontrast und Sättigung, Schatten "
                                  "etwas aufgehellt (für OLED-Bildschirme). Klarheit: etwas mehr Kontrast, Sättigung "
                                  "und Helligkeit. Wird ein Wert verändert, wird das Profil zu Eigenes. Das HUD "
                                  "ändert sich mit dem Bild, dieses Menü nicht.",
    [UI_MENU_COLOR_DEFAULT] = "Original",
    [UI_MENU_COLOR_VIVID] = "Lebendig (OLED)",
    [UI_MENU_COLOR_CLARITY] = "Klarheit",
    [UI_MENU_COLOR_CUSTOM] = "Eigenes",
    [UI_MENU_COLOR_BRIGHTNESS] = "Helligkeit",
    [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Wird zu jeder Farbe addiert; 0 lässt sie unverändert.",
    [UI_MENU_COLOR_CONTRAST] = "Kontrast",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Rückt Farben vom mittleren Grau weg (über 100 %) oder zu ihm hin; 100 % lässt "
                                    "sie unverändert.",
    [UI_MENU_COLOR_SATURATION] = "Sättigung",
    [UI_MENU_COLOR_SATURATION_DESC] = "Farbstärke gegenüber Grau; 100 % lässt sie unverändert.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Unter 1 hellt dunkle und mittlere Töne auf, über 1 dunkelt sie ab; 1 lässt sie "
                                 "unverändert.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "HDR-Ausgabe",
    [UI_MENU_HDR_DESC] = "Helle Lichter auf einem HDR-Bildschirm. Erfordert eingeschaltetes HDR in Windows („HDR "
                         "verwenden“) oder einen Wayland-Compositor mit Farbverwaltung; ohne bleibt das Bild SDR. "
                         "Wirkt nach einem Neustart. Das Farbprofil oben gilt für SDR und wird bei HDR nicht "
                         "verwendet.",
    [UI_MENU_HDR_PEAK] = "Spitzenhelligkeit",
    [UI_MENU_HDR_PEAK_DESC] = "Die Spitzenhelligkeit deines Bildschirms in Nits; die hellsten Lichter enden dort.",
    [UI_MENU_HDR_GAME] = "Spielhelligkeit",
    [UI_MENU_HDR_GAME_DESC] = "Nits des Bildweiß (Papierweiß). 203 ist der HDR-Referenzwert; in einem hellen Raum "
                              "höher stellen.",
    [UI_MENU_HDR_UI] = "Helligkeit von HUD und Menü",
    [UI_MENU_HDR_UI_DESC] = "Nits des Weiß von HUD und diesem Menü.",
    [UI_MENU_HDR_HUE] = "Farbtonkorrektur für Spitzlichter",
    [UI_MENU_HDR_HUE_DESC] = "Helle Farben wie Feuer und Funken gehen wie im eigenen SDR-Bild des Spiels ins Weiße "
                             "über, passend zum Licht, das sie werfen; 0 lässt sie voll gesättigt.",
    [UI_MENU_SHADOW_SCALE] = "Schattenauflösung",
    [UI_MENU_SHADOW_SCALE_DESC] = "Zeichnet die Schattenkarten der Sonne je Seite so viel größer als die 960x960 des "
                                  "Spiels: schärfere Schattenkanten und Blätterschatten. Wirkt beim nächsten Start.",
    [UI_MENU_PCSS] = "Weiche Schatten",
    [UI_MENU_PCSS_DESC] = "Sonnenschatten scharf, wo ein Objekt den Boden berührt, und weicher, je weiter der "
                          "Schatten fällt (PCSS). 0 behält den Filter des Spiels. Wirkt beim nächsten Start.",
    [UI_MENU_CONTACT_SHADOWS] = "Kontaktschatten",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Kleine Sonnenschatten, die den Schattenkarten entgehen: an Füßen, unter "
                                     "Steinen, im Gras und in Falten. Nach der Beleuchtung im Bildraum berechnet. "
                                     "Wirkt beim nächsten Start.",
    [UI_MENU_SHADOW_RANGE] = "Reichweite der Schattenkaskaden",
    [UI_MENU_SHADOW_RANGE_DESC] = "Verschiebt die Stufen, ab denen Schatten weicher werden (im Spiel 20, 40, 80 und "
                                  "160 m), weiter weg. Verteilt die Schattenkarte auf mehr Boden: Schattenauflösung "
                                  "mit erhöhen. Wirkt beim nächsten Start.",
    [UI_MENU_GRASS_RANGE] = "Grasreichweite",
    [UI_MENU_GRASS_RANGE_DESC] = "Wie weit um die Kamera herum Gras wächst (im Spiel 62,5 m). Höher hält das Gras auf "
                                 "Wiesen weiter draußen, statt es erst direkt vor dir wachsen zu lassen; niedriger "
                                 "zeichnet weniger davon. In Spielversion 1.4.3 verschiebt es auch die Stelle, an der "
                                 "Grashalme auftauchen: Sie reichen um die Wurzel des Werts weiter (bei 400 % doppelt "
                                 "so weit), und hohe Werte zeichnen mehr fernes Gras, was CPU- und GPU-Zeit kostet. "
                                 "Wirkt beim nächsten Start.",
    [UI_MENU_GRASS_FADE] = "Gras einblenden",
    [UI_MENU_GRASS_FADE_DESC] = "Nahes Gras, Blumen und kleine Steine werden beim Näherkommen allmählich sichtbar. Im "
                                "Spiel tauchen sie plötzlich auf. Nur für Spielversion 1.4.3.",
    [UI_MENU_DRAW_DISTANCE] = "Zeichendistanz",
    [UI_MENU_DRAW_DISTANCE_DESC] = "Wie weit das Spiel statische Szenerie (Geländeobjekte, Bäume, Felsen, Ruinen, Höhlen) "
                                   "lädt. Höher skaliert Anzeige- und Laderadius (1,20x, 1,35x, 1,50x) und verbreitert "
                                   "das mittlere LOD-Band (50 -> 60, 70, 80 m). Anzeigeradius max. 1000 m; Laderadius "
                                   "mind. 20 m über Anzeigeradius und max. 1050 m. Wirkt beim nächsten Start.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Subtil (1,20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Ausgewogen (1,35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Erweitert (1,50x)",
    [UI_MENU_DLSS_PRESET] = "DLSS-Modell",
    [UI_MENU_DLSS_PRESET_DESC] = "Welches DLSS-Modell läuft. Automatisch folgt der Empfehlung von NVIDIA je Modus: K "
                                 "für DLAA, Qualität und Ausgewogen, M für Leistung, L für Ultra-Leistung. J: etwas "
                                 "weniger Ghosting hinter bewegten Figuren, etwas mehr Flimmern. K: das schärfste "
                                 "Modell in jedem Modus. M: das neueste Modell von NVIDIA, ruhiger, kostet auf "
                                 "RTX-20- und RTX-30-Karten mehr. L: das Modell, das NVIDIA für Ultra-Leistung "
                                 "abstimmt. Wirkt sofort.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatisch",
    [UI_MENU_DLSS_PRESET_K] = "K (schärfstes)",
    [UI_MENU_DLSS_PRESET_J] = "J (weniger Ghosting)",
    [UI_MENU_DLSS_PRESET_M] = "M (ruhigstes, langsamer)",
    [UI_MENU_DLSS_PRESET_L] = "L (für Ultra-Leistung)",
    [UI_MENU_DLSS_CHARS] = "DLSS-Spuren an Figuren",
    [UI_MENU_DLSS_CHARS_DESC] = "Verringert die schwachen Spuren hinter bewegten Figuren, Tieren und dem, was sie "
                                "halten: DLSS nimmt dort weniger aus den vorigen Bildern. Eine stärkere Stufe "
                                "entfernt mehr von den Spuren und lässt diese Kanten etwas weniger glatt. Wirkt "
                                "sofort.",
    [UI_MENU_DLSS_CHARS_OFF] = "Aus",
    [UI_MENU_DLSS_CHARS_LIGHT] = "Leicht",
    [UI_MENU_DLSS_CHARS_MEDIUM] = "Mittel",
    [UI_MENU_DLSS_CHARS_FULL] = "Voll",
    [UI_MENU_DLSS] = "Skalierungsmodus",
    [UI_MENU_DLSS_DESC] = "Nativ glättet die Kanten der 3D-Szene in voller Auflösung. Qualität, Ausgewogen, Leistung "
                          "und Ultra-Leistung zeichnen sie mit 67, 58, 50 bzw. 33 %, und der Upscaler (DLSS oder FSR "
                          "3.1) skaliert sie hoch, was GPU-Zeit spart; sie ersetzen die 3D-Renderskalierung. Wirkt "
                          "sofort.",
    [UI_MENU_DLSS_DLAA] = "Nativ",
    [UI_MENU_DLSS_QUALITY] = "Qualität",
    [UI_MENU_DLSS_BALANCED] = "Ausgewogen",
    [UI_MENU_DLSS_PERFORMANCE] = "Leistung",
    [UI_MENU_DLSS_ULTRA] = "Ultra-Leistung",
    [UI_MENU_FXAA] = "Kantenglättung des Spiels (FXAA)",
    [UI_MENU_FXAA_DESC] = "Die FXAA-Kantenglättung des Spiels. Sie verwischt feine Details etwas; mit DLAA wird sie "
                          "nicht gebraucht.",
    [UI_MENU_REFLEX] = "Niedrige Latenz",
    [UI_MENU_REFLEX_DESC] = "Senkt die Systemlatenz. Ein nutzt NVIDIA Reflex (VK_NV_low_latency2); Ein + Boost hält zusätzlich die NVIDIA-GPU-Takte in CPU-begrenzten Szenen hoch. Automatisch nutzt Reflex auf NVIDIA und AMD Anti-Lag 2 (VK_AMD_anti_lag) auf AMD. Gilt nach einem Neustart.",
    [UI_MENU_REFLEX_AUTO] = "Automatisch",
    [UI_MENU_REFLEX_OFF] = "Aus",
    [UI_MENU_REFLEX_ON] = "Ein",
    [UI_MENU_REFLEX_BOOST] = "Ein + Boost",
    [UI_MENU_SCENE_UPSCALER] = "3D-Szenen-Upscaler",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Ein temporaler Upscaler für die 3D-Szene: glattere Kanten und weniger Flimmern, "
                                    "und in einem Modus unter Nativ zeichnet er die Szene kleiner und skaliert sie "
                                    "hoch, was GPU-Zeit spart. NVIDIA DLSS braucht eine NVIDIA-RTX-GPU und " DLSS_FILE
                                    " neben " EXE_FILE "; AMD FSR 3.1 läuft auf jeder GPU. Aus behält die eigene "
                                    "Skalierung des Spiels und FXAA. Das HUD bleibt unberührt; die Skalierung auf das "
                                    "Fenster und die Schärfe oben passen das Spielbild weiterhin an das Fenster an. "
                                    "Wirkt nach einem Neustart.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "Aus",
    [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: braucht eine NVIDIA-RTX-GPU",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: " DLSS_FILE " fehlt",
    [UI_MENU_FSR_SHARPNESS] = "FSR-Schärfe",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Nachschärfen der 3D-Szene nach AMD FSR 3.1 oder FSR 4; 0 schaltet es aus.",
    [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: für diese GPU nicht angeboten",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: Die FSR-Bibliotheken von AMD fehlen",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: nur unter Windows",
    [UI_MENU_SCENE_UPSCALER_XESS] = "Intel XeSS",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_GPU] = "XeSS: für diese GPU nicht angeboten",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_DLL] = "XeSS: libxess.dll fehlt",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_OS] = "XeSS: nur unter Windows",
    [UI_MENU_FPS_LIMIT] = "Bildratenbegrenzung",
    [UI_MENU_FPS_LIMIT_DESC] = "Die höchste Bildrate, die das Spiel zeichnet. Über 60 ist experimentell und erfordert "
                               "„Spieltempo folgt der Uhr“.",
    [UI_MENU_FPS_30] = "30 FPS",
    [UI_MENU_FPS_40] = "40 FPS",
    [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS",
    [UI_MENU_FPS_72] = "72 FPS",
    [UI_MENU_FPS_80] = "80 FPS",
    [UI_MENU_FPS_90] = "90 FPS",
    [UI_MENU_FPS_120] = "120 FPS",
    [UI_MENU_FPS_144] = "144 FPS",
    [UI_MENU_FPS_DISPLAY] = "Monitorfrequenz",
    [UI_MENU_FPS_DISPLAY_HZ] = "Monitorfrequenz (%.0f Hz)",
    [UI_MENU_FRAME_QUEUE] = "Bildwarteschlange",
    [UI_MENU_FRAME_QUEUE_DESC] = "Das Spiel beginnt ein Bild, während das vorige noch darauf wartet, angezeigt zu "
                                 "werden: viel weniger ausgelassene Bilder an der Bildratenbegrenzung, bis zu ein "
                                 "Bild mehr Eingabeverzögerung. Wirkt sofort.",
    [UI_MENU_FRAME_GEN] = "Bildgenerierung",
    [UI_MENU_FRAME_GEN_OFF] = "Aus",
    [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Ein erzeugtes Bild zwischen je zwei, die das Spiel zeichnet: doppelt so viele Bilder "
                               "auf dem Bildschirm, das Spiel bei der halben Bildratenbegrenzung und die Steuerung "
                               "etwa ein halbes Bild später. Für Bildschirme mit 120 Hz und mehr. Nicht mit HDR. "
                               "Wirkt sofort.",
    [UI_MENU_REALTIME] = "Spieltempo folgt der Uhr",
    [UI_MENU_REALTIME_DESC] = "Lässt das Spiel nach Echtzeit laufen, sodass ein langsames Bild das Spiel nicht "
                              "verlangsamt.",
    [UI_MENU_CLOTH_REALTIME] = "Stoff nach der Uhr",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Lässt auch Stoff und Haare nach Echtzeit laufen.",
    [UI_MENU_HIGHFPS_FIX] = "Korrekturen für hohe Bildraten",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Korrigiert Physik, die über 30 Bildern pro Sekunde falsch läuft, und Objekte, die "
                                 "über 60 durchsichtig oder unsichtbar bleiben.",
    [UI_MENU_CLIMB_FIX] = "Klettertempo-Korrektur",
    [UI_MENU_CLIMB_FIX_DESC] = "Hält das Klettern an Wänden und Leitern über 60 Bildern pro Sekunde auf voller "
                               "Geschwindigkeit, sodass Link oben ankommt.",
    [UI_MENU_GAME_LANG] = "Spielsprache",
    [UI_MENU_GAME_LANG_DESC] = "Sprache der Texte und Stimmen des Spiels.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatisch",
    [UI_MENU_OPERATION_MODE] = "Konsolenmodus",
    [UI_MENU_OPERATION_MODE_DESC] = "Ob das Spiel glaubt, im TV- oder Handheld-Modus zu laufen.",
    [UI_MENU_MODE_DOCKED] = "TV-Modus",
    [UI_MENU_MODE_HANDHELD] = "Handheld",
    [UI_MENU_ASSUME_FOCUS] = "Im Hintergrund weiterlaufen",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Ein (Standard): Das Spiel läuft weiter, während du in einem anderen Fenster bist, "
                                  "und die Tastatur bleibt still, bis das Fenster wieder vorne ist. Aus: Es pausiert, "
                                  "wenn sein Fenster den Fokus verliert, wie auf der Switch beim Drücken von Home; "
                                  "ein so unterbrochener Ladevorgang kann dauerhaft hängen bleiben.",
    [UI_MENU_SAVE_PROFILE] = "Speicherprofil", [UI_MENU_PLAYER] = "Spieler %d",
    [UI_MENU_SAVE_PROFILE_DESC] = "Jeder Spieler hat eigene Spielstände, Schnellspeicherstände und Spielzeit. Ein Wechsel startet das Spiel neu.",
    [UI_MENU_PLAY_TIME] = "Spielzeit",
    [UI_MENU_PLAY_TIME_DESC] = "Zeit im Spiel über alle Sitzungen, gezählt, solange das Spielfenster den Fokus hat "
                               "und das Spiel Bilder zeichnet. Gespeichert in playtime.txt im Profilordner, neben den "
                               "Spielständen.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min",
    [UI_MENU_PLAY_TIME_SESSION] = "diesmal: %s",
    [UI_MENU_MODS_BUILTIN] = "Im Port enthalten",
    [UI_MENU_MODS_INSTALLED] = "Installierte Mods",
    [UI_MENU_MODS_NONE] = "Noch keine Mods. Entpacke einen Mod in den Ordner mods, ein Ordner pro Mod mit seinem "
                          "romfs-Ordner darin, und starte das Spiel neu. TKMM kann seine zusammengeführten Mods "
                          "ebenfalls in einen Ordner dort exportieren.",
    [UI_MENU_MODS_OPEN] = "Mods-Ordner öffnen",
    [UI_MENU_MODS_OPEN_DESC] = "Zeigt den Ordner, aus dem das Spiel Mods lädt. Er wird angelegt, falls er fehlt.",
    [UI_MENU_MODS_ROW_DESC] = "Ersetzte Spieldateien: %u. Neu hinzugefügte Dateien: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u seiner Dateien kommen aus %s, das weiter oben in der Liste steht.",
    [UI_MENU_MODS_MOVE_HINT] = "Die obere Aktionstaste oder Strg+Hoch schiebt ihn nach oben, die linke Aktionstaste "
                               "oder Strg+Runter nach unten. Ändern zwei Mods dieselbe Datei, gewinnt der obere. "
                               "Änderungen wirken nach einem Neustart.",
    [UI_MENU_MODS_EMPTY] = "Dieser Ordner enthält keine romfs-, exefs- oder cheats-Dateien.",
    [UI_MENU_MODS_SUBSDK] = "Dieser Mod bringt eigenen Spielcode mit (ein subsdk-Plugin oder ein ersetztes main). Der "
                            "Port kann keine Codemodule laden, daher bleibt der ganze Mod aus.",
    [UI_MENU_MODS_EXEFS_LATER] = "Dieser Mod patcht den Spielcode (exefs). Das Spiel baut die Patches beim nächsten "
                                 "Start ein (ein Neubau von einigen Minuten); bis dahin bleibt der ganze Mod aus.",
    [UI_MENU_MODS_CHEATS] = "Cheats: %d. Schalte sie im Tab Cheats.",
    [UI_MENU_MODS_CHEATS_FILE] = "Cheats für diese Spielversion werden beim Start aus cheats\\%s in diesem Mod "
                                 "gelesen.",
    [UI_MENU_MODS_BAD_NAME] = "Der Ordnername enthält |, das die Mod-Liste als Trennzeichen verwendet. Benenne den "
                              "Ordner um.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u seiner Dateien sind für eine andere Spielversion gemacht und werden "
                                   "ausgelassen. Suche eine Version dieses Mods für deine Spielversion.",
    [UI_MENU_MODS_UNUSED] = "nicht verwendet",
    [UI_MENU_MODS_FPS60] = "60-FPS-Patch",
    [UI_MENU_MODS_FPS60_DESC] = "Der eigene Patch des Ports für 60 Bilder pro Sekunde. Einstellbar über die "
                                "Bildratenbegrenzung im Tab Spiel.",
    [UI_MENU_MODS_RES] = "Auflösungspatch",
    [UI_MENU_MODS_RES_DESC] = "Der eigene Patch des Ports für Auflösungen über 1080p. Einstellbar über die "
                              "Spielauflösung im Tab Bild.",
    [UI_MENU_MODS_QUICKMENU] = "Schnellmenü-Korrektur",
    [UI_MENU_MODS_QUICKMENU_DESC] = "Die Korrektur des Ports für den schwarzen Hintergrund der Waffen-, Schild- und "
                                    "Materialmenüs bei 60 FPS.",
    [UI_MENU_VOLUME] = "Lautstärke",
    [UI_MENU_VOLUME_DESC] = "Gesamtlautstärke des Spiels.",
    [UI_MENU_VOLUME_MUSIC] = "Musiklautstärke",
    [UI_MENU_VOLUME_MUSIC_DESC] = "Lautstärke der Hintergrundmusik.",
    [UI_MENU_VOLUME_SFX] = "Effektlautstärke",
    [UI_MENU_VOLUME_SFX_DESC] = "Lautstärke der Soundeffekte.",
    [UI_MENU_VOLUME_VOICE] = "Sprachlautstärke",
    [UI_MENU_VOLUME_VOICE_DESC] = "Lautstärke der Stimmen der Figuren.",
    [UI_MENU_AUDIO_CHANNELS] = "Lautsprecher",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Stereo- oder 5.1-Surround-Ausgabe. Automatisch wählt 5.1, wenn die "
                                    "Lautsprecherkonfiguration von Windows sechs oder mehr Kanäle hat. Wirkt nach "
                                    "einem Neustart.",
    [UI_MENU_CHANNELS_AUTO] = "Automatisch",
    [UI_MENU_CHANNELS_STEREO] = "Stereo",
    [UI_MENU_CHANNELS_51] = "5.1-Surround",
    [UI_MENU_AUDIO_DEVICE] = "Ausgabegerät",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Wo der Ton abgespielt wird. Systemstandard folgt dem Standardgerät von Windows. "
                                  "Ein gewähltes Gerät, das getrennt wird, fällt auf den Systemstandard zurück, bis "
                                  "es wieder da ist. Wirkt sofort.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "Systemstandard",
    [UI_MENU_MOTION] = "Bewegungssteuerung",
    [UI_MENU_MOTION_DESC] = "Zielen mit dem Gyroskop des Controllers.",
    [UI_MENU_GYRO_CALIBRATION] = "Gyro-Nullpunktkorrektur",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Zieht die Ruhedrift des Controllers ab, gemessen mit der Kalibrieren-Zeile "
                                      "darunter. Die Messwerte bleiben gespeichert, wenn dies aus ist.",
    [UI_MENU_GYRO_CALIBRATE] = "Gyro kalibrieren",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Misst die Ruhedrift des Gyroskops und entfernt sie. Lege den Controller ab oder "
                                    "halte ihn zwei Sekunden lang still.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Kalibrierung...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, kalibriert",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Kalibrierung misslungen",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "Controller bewegt: halte ihn still und versuche es erneut",
    [UI_MENU_GYRO_AUTO_BIAS] = "Gyro-Drift in Ruhe lernen",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Lernt die im Gyroskop verbleibende Drift, wann immer der Controller still auf "
                                    "einem Tisch liegt, und zieht sie ab. Für Bogenzielen, das auch nach der "
                                    "Kalibrierung langsam wegdriftet. Von einem Controller in der Hand wird nicht "
                                    "gelernt. Experimentell.",
    [UI_MENU_RUMBLE_STRENGTH] = "Vibrationsstärke",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "Wie stark der Controller vibriert.",
    [UI_MENU_RUMBLE_CURVE] = "Vibrationskurve",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Niedrigere Werte verstärken schwache Vibration.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Trigger-Vibration (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Lässt auch die Trigger eines Xbox-Controllers vibrieren.",
    [UI_MENU_PERF_OVERLAY_PAD] = "Leistungs-Overlay-Tastenkürzel",
    [UI_MENU_PERF_OVERLAY_PAD_DEFAULT] = "Standard (L3 + R3)",
    [UI_MENU_GROUP_SHORTCUTS] = "Tastenkürzel",
    [UI_MENU_PAD_GUIDE] = "Home / Guide",
    [UI_MENU_MENU_KEY] = "Taste für Einstellungsmenü",
    [UI_MENU_MENU_KEY_DESC] = "Tastaturtaste zum Öffnen und Schließen des Einstellungsmenüs. Entf deaktiviert sie.",
    [UI_MENU_MENU_ESC] = "Esc öffnet Einstellungsmenü",
    [UI_MENU_MENU_ESC_DESC] = "Wenn aus, öffnet Esc im Spiel weder das Einstellungsmenü noch gibt es den Mauszeiger frei. Ein offenes Menü schließt Esc weiterhin.",
    [UI_MENU_MENU_PAD] = "Controller-Taste für Menü",
    [UI_MENU_MENU_PAD_DESC] = "Controller-Taste oder Kombination zum Öffnen und Schließen des Einstellungsmenüs.",
    [UI_MENU_PERF_OVERLAY_KEY] = "Taste für Leistungs-Overlay",
    [UI_MENU_PERF_OVERLAY_KEY_DESC] = "Tastaturtaste zum Umschalten des Leistungs-Overlays (Aus, FPS, Voll). Entf deaktiviert sie.",
    [UI_MENU_PERF_OVERLAY_PAD_DESC] = "Standard: Beide Stick-Klicks schalten das Overlay um. Aus: Beide Klicks werden "
                                     "normal ans Spiel weitergegeben. F10 schaltet das Overlay weiterhin um.",
    [UI_MENU_PAD_LAYOUT] = "Tastenbelegung",
    [UI_MENU_PAD_LAYOUT_DESC] = "Welche Taste A ist. Nintendo: die rechte, wie auf der Switch. Xbox: die untere, wie "
                                "auf einem Xbox-Controller beschriftet (Kreuz auf einem PlayStation-Controller). "
                                "Automatisch wählt Nintendo für Controller mit Nintendo-Beschriftung und Xbox für die "
                                "übrigen. Welche Controller-Tasten das Spiel anzeigt, wird unter Tastensymbole "
                                "eingestellt.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatisch",
    [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A rechts)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A unten)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "aktiv: %s",
    [UI_MENU_PROMPTS] = "Tastensymbole",
    [UI_MENU_PROMPTS_DESC] = "Welche Controller-Tasten die Tastensymbole des Spiels zeigen. Nintendo: die eigenen des "
                             "Spiels. Xbox: LB, RB, LT, RT, Menü, Ansicht und ein Steuerkreuz, dazu A, B, X und Y so, "
                             "wie die Taste beschriftet ist, die die Tastenbelegung oben drückt (mit Nintendo (A "
                             "rechts) ist die rechte Taste mit B beschriftet, daher zeigen die Symbole für A ein B). "
                             "PlayStation: die Formen auf einem PlayStation-Controller (○ × △ □, L1, R1, L2, R2, "
                             "Options und Share) auf der Taste, die die Tastenbelegung oben drückt. PC: die Tasten "
                             "und Maustasten der Standardbelegung der Tastatur (E, Umschalt, Leertaste, "
                             "Linksklick...) und die Maus für die Kamera. Das Spiel liest seine Symbole beim Start, "
                             "daher ändern sie sich nach einem Neustart. Sie sind Teil der Spieldateien, daher behält "
                             "eine Taste, die du unter Steuerung umbelegst, ihr altes Symbol auf dem Bildschirm.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo",
    [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation",
    [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_AUTO] = "Automatisch",
    [UI_MENU_PROMPTS_LIVE] = "Live (das genutzte Gerät)",
    [UI_MENU_PROMPTS_MISSING] = "Symboldateien fehlen: Setup erneut ausführen",
    [UI_MENU_PROMPTS_FAILED] = "Symboldateien beschädigt: Setup erneut ausführen",
    [UI_MENU_PROMPTS_RESTART] = "Symbole ändern sich nach Neustart",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "aus bei einer Spielauflösung, die nicht 16:9 ist",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "kein Layout für dieses Format erstellt: Setup erneut ausführen",
    [UI_MENU_OUTPUT_RES_PREPARING] = "Layout wird im Hintergrund erstellt; ab dem nächsten Start verwendet",
    [UI_MENU_PROMPTS_PREPARING] = "Symboldateien werden im Hintergrund erstellt; ab dem nächsten Start verwendet",
    [UI_MENU_PREPARE_RETRY] = "Erneut versuchen",
    [UI_MENU_PREPARE_RETRY_DESC] = "Startet die Werkzeuge des Setups erneut, um das fehlende Oberflächen-Layout oder "
                                   "die Symboldateien der Tastensymbole im Hintergrund zu erstellen. Das Spiel läuft "
                                   "weiter; es verwendet sie ab seinem nächsten Start.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "die Werkzeuge des Setups starteten nicht: Setup erneut ausführen",
    [UI_MENU_PROMPTS_OFF_MODS] = "aus: ein RomFS-Mod ersetzt ihre Dateien",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "aus, solange TOTK_ROMFS_PATCHES gesetzt ist",
    [UI_MENU_RESTART] = "Jetzt neu starten",
    [UI_MENU_RESTART_DESC] = "Schließt das Spiel und startet es mit den neuen Symbolen erneut. Fortschritt seit dem "
                             "letzten Speichern geht verloren.",
    [UI_MENU_RESTART_CONFIRM] = "Spiel jetzt neu starten? Fortschritt seit dem letzten Speichern geht verloren.",
    [UI_MENU_RESTART_YES] = "Neu starten",
    [UI_MENU_RESTART_SAVING] = "Das Spiel speichert: Neustart ist gleich möglich.",
    [UI_MENU_GROUP_STICKS] = "Analogsticks",
    [UI_MENU_LSTICK_DEADZONE] = "Totzone linker Stick",
    [UI_MENU_RSTICK_DEADZONE] = "Totzone rechter Stick",
    [UI_MENU_STICK_DEADZONE_DESC] = "Wie weit sich ein Stick bewegen muss, bevor das Spiel es bemerkt. Erhöhe sie, "
                                    "wenn sich Figur oder Kamera von selbst bewegen: Stick loslassen, „Stick jetzt“ "
                                    "ablesen und die Totzone einige Prozent darüber setzen.",
    [UI_MENU_STICK_DEADZONE_NOW] = "Stick jetzt: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Mauskamera",
    [UI_MENU_MOUSE_MODE_DESC] = "Direkt: Die Kamera dreht sich so weit, wie sich die Maus bewegt, wie in einem "
                                "PC-Spiel, ohne Totzone oder Kurve des Sticks. Stick-Emulation: Die Maus wirkt wie der rechte Stick.",
    [UI_MENU_MOUSE_STICK] = "Stick-Emulation",
    [UI_MENU_MOUSE_DIRECT] = "Direkt",
    [UI_MENU_MENU_CURSOR] = "Maus in den Spielmenüs",
    [UI_MENU_MENU_CURSOR_DESC] = "In den eigenen Menüs des Spiels (Titel, Inventar, Läden, Antwortauswahl in "
                                 "Dialogen) erscheint der Zeiger: Das Element darunter wird ausgewählt, Linksklick "
                                 "bestätigt, Rechtsklick geht zurück. Nur wenn zuletzt die Maus oder eine Taste "
                                 "benutzt wurde, sodass die Menüs für einen Controller unverändert bleiben (Spiel "
                                 "1.4.3).",
    [UI_MENU_MAP_CLICK] = "Linksklick auf der Karte",
    [UI_MENU_MAP_CLICK_DESC] = "Auf der Karte des Purah-Pads drückt die linke Maustaste A am Kartencursor statt der "
                               "Taste, auf die sie gelegt ist (standardmäßig Y). Erfordert „Maus in den Spielmenüs“ "
                               "(Spiel 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Klicks im Dialog",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "Solange ein Dialogfenster offen ist, drückt Linksklick B (setzt den Text fort "
                                    "und überspringt sein schrittweises Einblenden) und Rechtsklick A, statt der "
                                    "Tasten, auf die sie gelegt sind (standardmäßig Y, das das Dialogprotokoll "
                                    "öffnet, und ZL). Bei der Antwortauswahl bleibt der Zeiger: Linksklick wählt "
                                    "(Spiel 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Spiel-Mauszeiger",
    [UI_MENU_POINTER_IMAGE_DESC] = "Solange der Cursor nicht gefangen ist (Spielmenüs, dieses Menü, nach Esc), zeigt "
                                   "das Fenster statt des Systempfeils eine eigene goldene Pfeilspitze, passend zur "
                                   "Skalierung des Bildschirms.",
    [UI_GAME_EXIT] = "Zum Desktop",
    [UI_GAME_EXIT_CONFIRM] = "Zum Desktop beenden?\nFortschritt seit dem letzten Speichern geht verloren.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Zum Desktop beenden?",
    [UI_GAME_EXIT_YES] = "Beenden",
    [UI_MENU_EXIT_BUTTONS] = "Zum Desktop in den Spielmenüs",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Zeigt „Zum Desktop“ im Reiter „System“ des Pausenmenüs (über „Zum Titelbildschirm“) "
        "und unten im Titelmenü, wo eine Switch 2 ohne Upgrade-Paket Nintendo Switch 2 Edition zeigt. "
        "Fragt zuerst nach und beendet das Spiel dann wie „Spiel beenden“: Fortschritt seit dem "
        "letzten Speichern geht verloren. Nur Spielversion 1.4.3.",
    [UI_GAME_EXIT_CLOSING] = "Das Spiel wird beendet...",
    [UI_MENU_QUICKSAVE] = "Schnellspeichern/-laden",
    [UI_MENU_QUICKSAVE_DESC] = "Eine Taste speichert das Spiel sofort, eine andere lädt diesen Spielstand (die zwei "
                               "Zeilen darunter: standardmäßig F6 und F7, wie in Half-Life), ohne Menü auf dem "
                               "Bildschirm. Nur Tastatur- und Maustasten, nur Spiel 1.4.3. Schnellspeichern fordert "
                               "vom Spiel eine seiner eigenen automatischen Speicherungen an, ersetzt also die "
                               "älteste automatische Speicherung (der manuelle Spielstand bleibt), behält eine Kopie "
                               "davon als Schnellspeicherstand (der Ordner quicksave im Profil) und zeigt \"Spiel "
                               "gespeichert\" oben im Bild. Schnellladen hält das Bild auf \"Schnellspeicherstand "
                               "wird geladen\", während es unsichtbar die Ladeliste des Spiels durchgeht, und das "
                               "Spiel lädt den Schnellspeicherstand (etwa 5 s). Wo das Spiel selbst keine "
                               "automatische Speicherung anlegen würde (Zwischensequenz, Dialog), wird nichts "
                               "gespeichert und die Zeile sagt das.",
    [UI_MENU_QUICKSAVE_KEY] = "Schnellspeichertaste",
    [UI_MENU_QUICKLOAD_KEY] = "Schnellladetaste",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "Die Taste, die Schnellspeichern oder Schnellladen auslöst; standardmäßig F6 und "
                                   "F7, wie in Half-Life. Wähle die Zelle und drücke eine beliebige Taste oder "
                                   "Maustaste; Entf lässt sie ohne Taste. Solange Schnellspeichern an ist, tun die "
                                   "beiden Tasten nichts anderes (ein Hinweis erscheint, wenn eine Belegung die Taste "
                                   "ebenfalls verwendet). totk.ini nimmt jeden Tastennamen der Belegungen "
                                   "(quicksave_key, quickload_key).",
    [UI_QS_SAVED] = "Spiel gespeichert",
    [UI_QS_LOADING] = "Schnellspeicherstand wird geladen",
    [UI_QS_NOT_NOW] = "Schnellspeichern ist gerade nicht möglich",
    [UI_QS_NONE] = "Noch kein Schnellspeicherstand vorhanden (die Schnellspeichertaste legt einen an)",
    [UI_QS_FAILED] = "Schnellspeichern fehlgeschlagen: siehe totk.log",
    [UI_QS_LOAD_FAILED] = "Schnellladen fehlgeschlagen: siehe totk.log",
    [UI_MENU_MOUSE_SENS] = "Mausempfindlichkeit der Kamera",
    [UI_MENU_MOUSE_SENS_DESC] = "Wie schnell die Maus die Kamera dreht.",
    [UI_MENU_MOUSE_STRIP_VERTICAL] = "Vertikale Maus in Schnelllisten",
    [UI_MENU_MOUSE_STRIP_VERTICAL_DESC] = "Im direkten Mausmodus erzeugt vertikale Mausbewegung in Steuerkreuz-Schnelllisten Schritte nach oben und unten auf dem rechten Stick (für 2D-Mods wie Material Columns). Pro Schritt zählt nur die dominante Achse.",
    [UI_MENU_WALK_KEY] = "Gehen-Taste",
    [UI_MENU_WALK_KEY_DESC] = "Gedrückt halten, um die Tastatur-Sticks nur teilweise zu neigen, sodass die Tastatur "
                              "geht statt rennt. Der Geh-Anteil legt fest, wie weit. Controller und Maus sind nicht "
                              "betroffen.",
    [UI_MENU_WALK_KEY_TAKEN] = "auch %s",
    [UI_MENU_TOGGLE_ZL] = "ZL umschalten",
    [UI_MENU_TOGGLE_ZL_DESC] = "Die zugewiesene Tastatur- oder Maustaste einmal drücken, um ZL zu halten, und erneut, um loszulassen. Die Gamepad-Steuerung bleibt unverändert.",
    [UI_MENU_WALK_SCALE] = "Geh-Anteil",
    [UI_MENU_WALK_SCALE_DESC] = "Die Neigung der Tastatur-Sticks, solange die Gehen-Taste gehalten wird. Die Hälfte "
                                "ist Gehen, volle Neigung Rennen.",
    [UI_MENU_FREECAM] = "Freie Kamera",
    [UI_MENU_FREECAM_DESC] = "Lässt eine Tastenkombination oder eine Taste darunter die Ansicht von Link lösen und "
                             "frei fliegen. Standardmäßig aus: Ist sie aus, läuft der Kameracode des Spiels "
                             "unverändert. Wirkt nach einem Neustart. Spielversionen 1.1.0 und 1.4.3.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Schalte oben Freie Kamera ein und starte dann neu",
    [UI_MENU_FREECAM_PAD] = "Freie-Kamera-Kombi",
    [UI_MENU_FREECAM_PAD_DESC] = "Gleichzeitig gedrückte Controller-Tasten, die die Ansicht durch drei Stufen "
                                 "schalten: Sie verlässt Link und fliegt, sie bleibt, wo sie gelassen wurde, während "
                                 "Link weiterspielt, und sie kehrt zurück. Während sie fliegt, erhält das Spiel keine "
                                 "Eingaben: Der linke Stick fliegt entlang der Blickrichtung und seitwärts, die "
                                 "Trigger nach oben und unten, der rechte Stick dreht, und jeder Druck auf L oder R "
                                 "halbiert oder verdoppelt das Tempo. Bei festgestellter Ansicht geht Link dorthin, "
                                 "wohin der linke Stick auf dem Bildschirm zeigt. Spielversionen 1.1.0 und 1.4.3.",
    [UI_MENU_FREECAM_PAD_V143] = "Nur Spielversionen 1.1.0 und 1.4.3",
    [UI_MENU_FREECAM_KEY] = "Freie-Kamera-Taste",
    [UI_MENU_FREECAM_KEY_DESC] = "Eine Taste, die die Ansicht durch dieselben Stufen schaltet: Sie verlässt Link und "
                                 "fliegt, sie bleibt, während Link weiterspielt, und sie kehrt zurück. Während sie "
                                 "fliegt: W A S D fliegen entlang der Blickrichtung und seitwärts, die auf ZR und ZL "
                                 "gelegten Tasten (standardmäßig X und Z) nach oben und unten, Maus und Pfeiltasten "
                                 "drehen, und die auf L und R gelegten Tasten (Q und R) halbieren oder verdoppeln das "
                                 "Tempo. Spielversionen 1.1.0 und 1.4.3.",
    [UI_MENU_GAME_V143_ONLY] = "Nur Spielversion 1.4.3",
    [UI_SAGE_TULIN] = "Tulin",
    [UI_SAGE_RIJU] = "Riju",
    [UI_SAGE_YUNOBO] = "Yunobo",
    [UI_SAGE_SIDON] = "Sidon",
    [UI_SAGE_TITLE] = "BUND DER WEISEN",
    [UI_SAGE_SUBTITLE] = "VIER WEISE · VIER SCHWÜRE",
    [UI_SAGE_CHOOSE] = "Richtung wählen",
    [UI_SAGE_HINT] = "STEUERKREUZ",
    [UI_SAGE_SELECTED] = "GEWÄHLT",
    [UI_SAGE_NO_VOW] = "Schwur fehlt",
    [UI_SAGE_LOCKED] = "Gesperrt",
    [UI_SAGE_DISMISSED] = "Abwesend",
    [UI_SAGE_COOLDOWN] = "Lädt auf",
    [UI_SAGE_UNAVAILABLE] = "Nicht verfügbar",
    [UI_SAGE_READY] = "Bereit",
    [UI_SAGE_SECONDS] = "%.0f s",
    [UI_SAGE_DPAD] = "Steuerkreuz",
    [UI_SAGE_CAST] = "Einsetzen",
    [UI_SAGE_BACK] = "Zurück",
    [UI_ACH_S_SAGE_WIND] = "Weiser des Windes",
    [UI_ACH_S_SAGE_LIGHTNING] = "Weise des Donners",
    [UI_ACH_S_SAGE_FIRE] = "Weiser des Feuers",
    [UI_ACH_S_SAGE_WATER] = "Weiser des Wassers",
    [UI_MENU_SAGE_COVENANT] = "Weisenrad",
    [UI_MENU_SAGE_COVENANT_DESC] = "Halte L gedrückt, wähle das Feld oben links und lasse L los. Das Steuerkreuz aktiviert die Fähigkeit eines Weisen. B bricht ab, Minus öffnet die Karte.",
    [UI_MENU_SAGE_PROMPT] = "Hinweise bei Weisen",
    [UI_MENU_SAGE_PROMPT_LOCKED] = "Aktiviere das Weisenrad, um Interaktionen mit A in der Nähe zu deaktivieren.",
    [UI_MENU_SAGE_PROMPT_DESC] = "Zeigt die A-Taste in der Nähe von Weisen an. Beim Gleiten und auf Fahrzeugen bleiben die Hinweise sichtbar.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Gameplay-Anpassungen",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Gameplay-Anpassungen",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Mausrad-Steuerung für Drehung und Abstand der Ultrahand, Wechsel von "
                                             "Gegenständen und Waffen und sanften Karten-Zoom.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Ultrahand-Drehung per Mausrad",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Mit der Ultrahand gehaltene Objekte direkt mit dem Mausrad drehen.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Ultrahand-Drehachse mit C",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "C beim Scrollen halten, um gehaltene Objekte um die andere Achse zu "
                                               "drehen.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Ultrahand-Drehempfindlichkeit",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "Wie schnell das Mausrad gehaltene Objekte dreht.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Ultrahand-Abstand per Mausrad",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Rechtsklick + Mausrad schiebt gehaltene Objekte weg oder zieht sie "
                                                 "heran.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Ultrahand-Abstandsempfindlichkeit",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "Wie schnell das Mausrad den Objektabstand ändert.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Waffenwahl per Mausrad",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Beim freien Erkunden das Mausrad drehen, um Waffen zu wechseln. Mit E "
                                           "bestätigen.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Empfindlichkeit der Waffenwahl",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Nötige Mausrad-Schritte bis zur nächsten Waffe.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Schnellmenü-Auswahl per Mausrad",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Das Mausrad drehen, um bei offenem Schnellauswahlmenü durch die Gegenstände "
                                         "zu blättern.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Mausrad-Empfindlichkeit im Schnellmenü",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Nötige Mausrad-Schritte, um in Schnellauswahlmenüs zum nächsten "
                                               "Gegenstand zu gelangen.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Schnellmenü-Navigation mit A / D",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "A / D drücken, um in Schnellauswahlmenüs nach links und rechts zu wechseln.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Sanfter Karten-Zoom",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Sanfter Zoom mit Nachlauf auf der Karte des Purah-Pads per Mausrad.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Karten-Zoomempfindlichkeit",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "Wie schnell das Mausrad die Karte zoomt.",
    [UI_MENU_STICK_SENS] = "Kameratempo des Sticks",
    [UI_MENU_STICK_SENS_DESC] = "Vervielfacht das Kameratempo des rechten Sticks im Spiel, Höchsttempo "
                                "eingeschlossen, bei jeder der fünf Kameraempfindlichkeiten des Spiels. Die Maus "
                                "behält ihre eigene Einstellung.",
    [UI_BINDS_HELP] = "Wähle eine Zelle und drücke A oder Enter, dann die Taste, Maustaste oder Controller-Taste. "
                      "Entf oder X leert eine Zelle. Eine schon belegte Taste wandert hierher; eine Controller-Taste "
                      "tauscht mit der, die sie ersetzt.",
    [UI_BINDS_COL_KEY1] = "Taste 1",
    [UI_BINDS_COL_KEY2] = "Taste 2",
    [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Tasten",
    [UI_BINDS_GROUP_MOVE] = "Bewegung",
    [UI_BINDS_GROUP_CAMERA] = "Kamera",
    [UI_BINDS_PRESS_KEY] = "Drücke eine Taste oder Maustaste für %s",
    [UI_BINDS_PRESS_PAD] = "Drücke eine Controller-Taste für %s",
    [UI_BINDS_CANCEL_HINT] = "Esc bricht ab, oder %d s warten",
    [UI_BINDS_TAKEN] = "%s wurde von %s entfernt",
    [UI_BINDS_SWAPPED] = "%s mit %s getauscht",
    [UI_BINDS_RESET] = "Alle Tasten zurücksetzen",
    [UI_BINDS_RESET_DESC] = "Zurück zu den Standardtasten und Controller-Tasten. Die Tastenbelegung oben gilt wieder: "
                            "umbelegte Controller-Tasten bleiben bis zu diesem Zurücksetzen, wo du sie hingelegt hast.",
    [UI_BIND_A] = "A",
    [UI_BIND_B] = "B",
    [UI_BIND_X] = "X",
    [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Linker Stick drücken",
    [UI_BIND_RCLICK] = "Rechter Stick drücken",
    [UI_BIND_L] = "L",
    [UI_BIND_R] = "R",
    [UI_BIND_ZL] = "ZL",
    [UI_BIND_ZR] = "ZR",
    [UI_BIND_PLUS] = "Plus",
    [UI_BIND_MINUS] = "Minus",
    [UI_BIND_LEFT] = "Steuerkreuz links",
    [UI_BIND_UP] = "Steuerkreuz oben",
    [UI_BIND_RIGHT] = "Steuerkreuz rechts",
    [UI_BIND_DOWN] = "Steuerkreuz unten",
    [UI_BIND_LSTICK_LEFT] = "Nach links",
    [UI_BIND_LSTICK_UP] = "Vorwärts",
    [UI_BIND_LSTICK_RIGHT] = "Nach rechts",
    [UI_BIND_LSTICK_DOWN] = "Rückwärts",
    [UI_BIND_RSTICK_LEFT] = "Kamera links",
    [UI_BIND_RSTICK_UP] = "Kamera hoch",
    [UI_BIND_RSTICK_RIGHT] = "Kamera rechts",
    [UI_BIND_RSTICK_DOWN] = "Kamera runter",
    [UI_BIND_DESC_A] = "Interagieren, aufheben, sprechen.",
    [UI_BIND_DESC_B] = "Rennen, abbrechen, zurück.",
    [UI_BIND_DESC_X] = "Springen.",
    [UI_BIND_DESC_Y] = "Angreifen.",
    [UI_BIND_DESC_LCLICK] = "Schleichen.",
    [UI_BIND_DESC_RCLICK] = "Ego-Ansicht.",
    [UI_BIND_DESC_L] = "Fähigkeiten.",
    [UI_BIND_DESC_R] = "Waffe werfen.",
    [UI_BIND_DESC_ZL] = "Schild, Anvisieren.",
    [UI_BIND_DESC_ZR] = "Bogen.",
    [UI_BIND_DESC_PLUS] = "Menü, Inventar.",
    [UI_BIND_DESC_MINUS] = "Karte.",
    [UI_BIND_DESC_DPAD] = "Schnellauswahl.",
    [UI_BIND_DESC_MOVE] = "Bewegt Link wie der linke Stick. Der linke Stick des Controllers funktioniert immer auch.",
    [UI_BIND_DESC_CAMERA] = "Dreht die Kamera wie der rechte Stick. Maus und rechter Stick des Controllers "
                            "funktionieren immer auch.",
    [UI_BIND_SHAKE] = "Kamerastick schütteln",
    [UI_BIND_DESC_SHAKE] = "Bewegt den rechten Stick für das Spiel hin und her: löst ein verbundenes Teil von dem, "
                           "was die Ultrahand hält. Gedrückt halten schüttelt weiter.",
    [UI_KEY_SPACE] = "Leertaste",
    [UI_KEY_TAB] = "Tab",
    [UI_KEY_LSHIFT] = "Umschalt links",
    [UI_KEY_LCTRL] = "Strg links",
    [UI_KEY_UP] = "Pfeil hoch",
    [UI_KEY_DOWN] = "Pfeil runter",
    [UI_KEY_LEFT] = "Pfeil links",
    [UI_KEY_RIGHT] = "Pfeil rechts",
    [UI_KEY_MOUSE_L] = "Linke Maustaste",
    [UI_KEY_MOUSE_R] = "Rechte Maustaste",
    [UI_KEY_MOUSE_M] = "Mittlere Maustaste",
    [UI_KEY_MOUSE_X1] = "Maustaste 4",
    [UI_KEY_MOUSE_X2] = "Maustaste 5",
    [UI_KEY_ENTER] = "Enter",
    [UI_KEY_BACKSPACE] = "Rücktaste",
    [UI_KEY_RSHIFT] = "Umschalt rechts",
    [UI_KEY_RCTRL] = "Strg rechts",
    [UI_KEY_LALT] = "Alt",
    [UI_KEY_CAPSLOCK] = "Feststell",
    [UI_KEY_INSERT] = "Einfg",
    [UI_KEY_DELETE] = "Entf",
    [UI_KEY_HOME] = "Pos1",
    [UI_KEY_END] = "Ende",
    [UI_KEY_PAGEUP] = "Bild hoch",
    [UI_KEY_PAGEDOWN] = "Bild runter",
    [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Untere Taste",
    [UI_PAD_EAST] = "Rechte Taste",
    [UI_PAD_WEST] = "Linke Taste",
    [UI_PAD_NORTH] = "Obere Taste",
    [UI_PAD_LSTICK] = "Linker Stick",
    [UI_PAD_RSTICK] = "Rechter Stick",
    [UI_PAD_L] = "Linke Schultertaste",
    [UI_PAD_R] = "Rechte Schultertaste",
    [UI_PAD_START] = "Start",
    [UI_PAD_BACK] = "Zurück",
    [UI_PAD_DPAD_LEFT] = "Steuerkreuz links",
    [UI_PAD_DPAD_UP] = "Steuerkreuz oben",
    [UI_PAD_DPAD_RIGHT] = "Steuerkreuz rechts",
    [UI_PAD_DPAD_DOWN] = "Steuerkreuz unten",
    [UI_PAD_ZL] = "Linker Trigger",
    [UI_PAD_ZR] = "Rechter Trigger",
    [UI_PAD_LPADDLE1] = "Linke Rücktaste",
    [UI_PAD_RPADDLE1] = "Rechte Rücktaste",
    [UI_PAD_LPADDLE2] = "Linke Rücktaste 2",
    [UI_PAD_RPADDLE2] = "Rechte Rücktaste 2",
    [UI_PAD_TOUCHPAD] = "Touchpad-Klick",
    [UI_PAD_CROSS] = "Kreuz",
    [UI_PAD_CIRCLE] = "Kreis",
    [UI_PAD_SQUARE] = "Quadrat",
    [UI_PAD_TRIANGLE] = "Dreieck",
    [UI_MENU_AMIIBO_DIR] = "Amiibo-Ordner",
    [UI_MENU_AMIIBO_OPEN] = "Öffnen",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Standardordner",
    [UI_MENU_AMIIBO_REFRESH] = "Aktualisieren",
    [UI_MENU_AMIIBO_PICK] = "Amiibo-Dumps (.bin- oder .nfc-Dateien mit 540 Byte):",
    [UI_MENU_AMIIBO_NO_DIR] = "Der Ordner %s kann nicht geöffnet werden",
    [UI_MENU_AMIIBO_READER] = "NFC-Leser",
    [UI_MENU_AMIIBO_STATE] = "Leser:",
    [UI_MENU_AMIIBO_STATE_IDLE] = "bereit",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "das Spiel wartet auf ein Amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "Amiibo auf dem Leser",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "das Spiel liest das Amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "aus",
    [UI_MENU_AMIIBO_FILE] = "Gewählte Datei:",
    [UI_MENU_AMIIBO_NO_FILE] = "(keine Datei gewählt)",
    [UI_MENU_AMIIBO_TAP] = "Amiibo auflegen",
    [UI_MENU_AMIIBO_REMOVE] = "Amiibo abnehmen",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Amiibo nach dem Auflegen von selbst abnehmen",
    [UI_MENU_AMIIBO_HOLD] = "Zeit auf dem Leser",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo auf dem Leser:",
    [UI_MENU_AMIIBO_NO_TAG] = "Kein Amiibo auf dem Leser.",
    [UI_MENU_AMIIBO_TAG_FILE] = "Datei: %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Figur %s, Serie %02x, Nummer %04x, Typ %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID: %s",
    [UI_MENU_AMIIBO_READY] = "Bereit",
    [UI_MENU_AMIIBO_TAPPED] = "Aufgelegt: %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "Kein Amiibo-Dump (540-Byte-NTAG215): %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo abgenommen",
    [UI_MENU_AMIIBO_STATUS] = "Status: %s",
    [UI_MENU_MENU_LANG] = "Menüsprache",
    [UI_MENU_MENU_LANG_DESC] = "Sprache dieses Menüs und der Leistungsanzeige.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatisch (aus Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Zeigt \"Spielt TotK Recomp\" mit der Spielzeit in deinem Discord-Status, solange "
                                 "das Spiel läuft. discord_app_id und discord_image in totk.ini wählen die Anwendung.",
    [UI_MENU_GROUP_COMPANION] = "Begleit-Apps", [UI_MENU_CONTROL] = "Verbindung für Karten-Apps",
    [UI_MENU_CONTROL_DESC] = "Lässt eine Karte oder eine andere App auf diesem PC Link folgen: Sie kann lesen, wo er ist und "
                             "wohin er blickt. Nur Programme auf diesem PC können sich verbinden, und sie können im Spiel "
                             "nichts ändern. Anderer Port: control in totk.ini.",
    [UI_MENU_CONTROL_ON] = "Ein, Port %s", [UI_MENU_CONTROL_LISTENING] = "wartet auf Verbindungen",
    [UI_MENU_CONTROL_BUSY] = "Port belegt",
    [UI_MENU_ADV_WARNING] = "Diese Einstellungen dienen Tests und der Fehlersuche. Ändere sie nur, wenn du weißt, "
                            "warum.",
    [UI_MENU_GROUP_SCHED] = "Zeitplanung",
    [UI_MENU_GROUP_SHADERS] = "Shader und Pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Texturen und Speicher",
    [UI_MENU_GROUP_FIXES] = "Render-Korrekturen",
    [UI_MENU_GROUP_VULKAN] = "Vulkan",
    [UI_MENU_GROUP_DIAG] = "Diagnose",
    [UI_MENU_ASYNC_PREEMPT] = "Unterbrechung auf virtuellen Kernen",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Erlaubt einem Spiel-Thread, einen anderen auf demselben virtuellen Kern zu "
                                   "unterbrechen.",
    [UI_MENU_PREEMPT_OFF] = "Aus",
    [UI_MENU_PREEMPT_ON] = "Ein",
    [UI_MENU_PREEMPT_INHERIT] = "Nur Vererbung",
    [UI_MENU_REPLAY_ASYNC] = "GPU-Bildvorbereitung im eigenen Thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Bereitet Bilder für die GPU in einem eigenen Thread statt im Spiel-Thread vor. "
                                  "Fügt bis zu ein Bild Latenz hinzu.",
    [UI_MENU_REPLAY_WORKERS] = "GPU-Vorbereitungsthreads",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Bereitet große Bilder auf mehreren Threads gleichzeitig für die GPU vor. Hilft, "
                                    "wenn die CPU die Bildrate begrenzt; braucht 8 oder mehr logische Prozessoren. "
                                    "Aus bereitet auf einem Thread vor.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "jetzt: %s",
    [UI_MENU_TIMER_1MS] = "Windows-Timer mit 1 ms",
    [UI_MENU_TIMER_1MS_DESC] = "Erhöht die Auflösung des Systemtimers auf 1 ms für gleichmäßigere Bildzeiten.",
    [UI_MENU_SYNC_AHEAD] = "Ein Bild vor der GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "Das Spiel baut das nächste Bild, während die Grafikkarte noch das vorige zeichnet. Mehr Bilder pro Sekunde, ein Bild mehr Eingabeverzögerung.",
    [UI_MENU_HOST_CHECKPOINT] = "Schnelle Kernübergabe",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "Ein Spiel-Thread gibt seinen virtuellen Kern an einen wichtigeren ab, sobald er den Code des Ports verlässt, nicht erst beim nächsten Systemaufruf.",
    [UI_MENU_PIPE_WAIT] = "Umgang mit wartenden Draws",
    [UI_MENU_PIPE_WAIT_DESC] = "Standard behält die aktuelle Zeitplanung mit einem reservierten Worker für wartende "
                               "Draws; Alt (Draw) verwendet die vorherige Zeitplanung.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Standard",
    [UI_MENU_PIPE_WAIT_DRAW] = "Alt (Draw)",
    [UI_MENU_PIPE_SKIP] = "Übersprungene Draws beim Pipeline-Bau",
    [UI_MENU_PIPE_SKIP_DESC] = "Welche Draws verworfen werden, statt auf ihre Pipeline zu warten.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Streng",
    [UI_MENU_PIPE_SKIP_ANY] = "Alle",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Vollbild-Durchgänge",
    [UI_MENU_LIB_PREBUILD] = "Vorbau der Stufenbibliotheken",
    [UI_MENU_LIB_PREBUILD_DESC] = "Baut Shader-Stufenbibliotheken vorab im Hintergrund.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Threads für den Vorbau der Stufenbibliotheken",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Threads für den Vorbau; Automatisch wählt eine Zahl passend zur CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Pipeline-Vorbau",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Baut bekannte Pipelines vorab.",
    [UI_MENU_PREWARM_XLATE] = "Übersetzer vorwärmen",
    [UI_MENU_PREWARM_XLATE_DESC] = "Threads, die bekannte Shader beim Start übersetzen; Automatisch nimmt die Hälfte "
                                   "der CPU-Threads, höchstens 16.",
    [UI_MENU_GPL] = "Grafik-Pipeline-Bibliothek",
    [UI_MENU_GPL_DESC] = "Verwendet die Vulkan-Erweiterung für Pipeline-Bibliotheken; ausschalten, wenn dein Treiber "
                         "damit Probleme macht.",
    [UI_MENU_ASTC] = "ASTC-Texturdekodierung",
    [UI_MENU_ASTC_DESC] = "Wo komprimierte ASTC-Texturen dekodiert werden.",
    [UI_MENU_ASTC_AUTO] = "Automatisch",
    [UI_MENU_ASTC_GPU] = "GPU-Shader",
    [UI_MENU_ASTC_NATIVE] = "Nativ",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "GPU-Speichermodus",
    [UI_MENU_MEMORY_DESC] = "Wie der Spielspeicher mit der GPU geteilt wird.",
    [UI_MENU_MEMORY_AUTO] = "Automatisch",
    [UI_MENU_MEMORY_IMPORT] = "Import",
    [UI_MENU_MEMORY_MIRROR] = "Spiegel",
    [UI_MENU_MEMORY_VERIFY] = "Prüfen",
    [UI_MENU_TEX_ALIAS] = "Textur-Aliasing",
    [UI_MENU_TEX_ALIAS_DESC] = "Eine neue Textur im Speicher einer lebenden Textur beginnt mit deren Inhalt statt "
                               "leer.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Texturspeicher-Grenze",
    [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Prozent des Videospeichers, ab dem vom Spiel freigegebene Texturen verworfen "
                                       "werden (sie kommen bei Bedarf aus dem Speicher zurück). 0 behält sie.",
    [UI_MENU_ASTC_BC] = "ASTC zu BC3 komprimieren",
    [UI_MENU_ASTC_BC_DESC] = "Mit dem GPU-Dekoder: kodiert dekodierte ASTC-Texturen zu BC3 um, ein Viertel des "
                             "Videospeichers. Für GPUs mit 4 GB oder weniger; Texturen wirken etwas klotziger.",
    [UI_MENU_LOD_GUARD] = "LOD-Schutz",
    [UI_MENU_LOD_GUARD_DESC] = "Verhindert, dass Objekte für ein Bild an der falschen Stelle aufblitzen oder die "
                               "Ferne flach wirkt, indem gewartet wird, bis das Spiel die Detailstufen-Daten fertig "
                               "geschrieben hat, bevor die GPU sie liest.",
    [UI_MENU_FIX_C0] = "Konstantpuffer-Korrektur",
    [UI_MENU_FIX_C0_DESC] = "Füllt die vom Treiber reservierte Konstantbank c0 (Speichergrößen, Dispatch-Größe, "
                            "Punktgröße, Basisinstanz), statt Nullen zu lesen.",
    [UI_MENU_FIX_ZERO] = "Neuen GPU-Speicher nullen",
    [UI_MENU_FIX_ZERO_DESC] = "Neue GPU-Speicherpools beginnen mit Nullen gefüllt, wie Switch-Speicher.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Partikel nach DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "Mit DLAA werden Staub und andere Partikel über das bereits von DLSS "
                                        "geglättete Bild gezeichnet, so wie das Spiel sie ohne DLSS zeichnet: Kleine "
                                        "Partikel im Nebel (Schreine) verschwinden nicht mehr und ziehen keine Spuren "
                                        "mehr. Nebel und Wolken gehen weiterhin durch DLSS, sodass ferne Kanten vor "
                                        "dem Himmel sauber bleiben. Aus: DLSS verarbeitet auch die Partikel, wie "
                                        "bisher. Nur im DLAA-Modus; die hochskalierenden DLSS-Modi verarbeiten sie "
                                        "immer. Wirkt sofort.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Feste DLSS-Belichtung",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS nimmt die Helligkeit des Spielbilds, wie sie ist, statt die Belichtung "
                                         "aus jedem Bild zu schätzen: In dunklen Szenen (Untergrund) werden große "
                                         "neblige Flächen nicht mehr für ein Bild dunkler oder heller, während sich "
                                         "die Kamera bewegt. Aus: DLSS schätzt die Belichtung selbst, wie bisher. "
                                         "Wirkt sofort.",
    [UI_MENU_BIND_SKIP] = "Wiederholte Bindungen überspringen",
    [UI_MENU_BIND_SKIP_DESC] = "Optimierung: überspringt unveränderte Bindungen.",
    [UI_MENU_SHADER_MEMO] = "Shader-Merker",
    [UI_MENU_SHADER_MEMO_DESC] = "Optimierung: merkt sich Shader-Abfragen.",
    [UI_MENU_PIPE_MEMO] = "Pipeline-Merker",
    [UI_MENU_PIPE_MEMO_DESC] = "Optimierung: verwendet die Pipeline des vorigen Draws erneut, wenn sich sein Zustand "
                               "wiederholt.",
    [UI_MENU_TEX_MEMO] = "Texturbindungs-Merker",
    [UI_MENU_TEX_MEMO_DESC] = "Optimierung: merkt sich Texturdeskriptoren zwischen Draws.",
    [UI_MENU_DESC_TEMPLATE] = "Deskriptor-Vorlagen",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Optimierung: aktualisiert Deskriptoren gebündelt.",
    [UI_MENU_PUSH_SKIP] = "Wiederholte Push-Konstanten überspringen",
    [UI_MENU_PUSH_SKIP_DESC] = "Optimierung: überspringt unveränderte Push-Konstanten.",
    [UI_MENU_SPLIT_DRAWS] = "Frühe GPU-Übergabe",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Übergibt GPU-Arbeit zwischen Durchgängen alle N Draws in Teilen, damit die GPU "
                                 "früher beginnt; 0 schaltet es aus.",
    [UI_MENU_VK_VALIDATION] = "Validierungsschicht",
    [UI_MENU_VK_VALIDATION_DESC] = "Prüft jeden Vulkan-Aufruf und verlangsamt das Spiel stark.",
    [UI_MENU_VK_VALIDATION_MISSING] = "Die Validierungsschicht ist nicht installiert.",
    [UI_MENU_VK_DYN_VERTEX] = "Dynamischer Vertex-Zustand",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Erzwingt dynamische Vertex-Eingabe an oder aus; der Standard hängt von der GPU ab.",
    [UI_MENU_VK_DYN_A2C] = "Dynamisches Alpha-to-Coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Erzwingt dynamisches Alpha-to-Coverage an oder aus. Standard: aus beim AMD-Treiber "
                                "für RDNA 2 und älter, der Figuren damit schwarz zeichnet, sonst an.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Subgroup-Größe festlegen",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Legt die Subgroup-Größe der Shader fest.",
    [UI_MENU_TRACE] = "Leistungsprotokoll",
    [UI_MENU_TRACE_DESC] = "Schreibt Bildzeiten in eine Datei.",
    [UI_MENU_FLIGHT] = "Flugschreiber",
    [UI_MENU_FLIGHT_DESC] = "Hält einen kurzen Verlauf und speichert ihn, wenn ein Bild hängt.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Hänger-Schwelle (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Bildzeit, die als Hänger zählt.",
    [UI_MENU_PASS_CRUMBS] = "GPU-Durchgangsmarken",
    [UI_MENU_PASS_CRUMBS_DESC] = "Nach einem GPU-Absturz nennt das Protokoll den Render-Durchgang, der gerade lief. "
                                 "Automatisch: nur AMD. Ein: auch NVIDIA, mit geringen Leistungskosten.",
    [UI_MENU_INPUT_RECORD] = "Eingabeaufzeichnung",
    [UI_MENU_INPUT_RECORD_DESC] = "Schreibt deine Eingaben für Fehlerberichte in eine Datei.",
    [UI_MENU_OPEN_LOG] = "Protokollordner öffnen",
    [UI_MENU_OPEN_LOG_DESC] = "Zeigt den Ordner mit den Protokolldateien.",
    [UI_MENU_COPY_INFO] = "Systeminfo kopieren",
    [UI_MENU_COPY_INFO_DESC] = "Kopiert GPU, Treiber, CPU, RAM und geänderte Einstellungen in die Zwischenablage.",
    [UI_MENU_COPY_INFO_DONE] = "Kopiert",
    [UI_MENU_ACTION_FAILED] = "hat nicht funktioniert",
    [UI_MENU_RESET] = "Alle Einstellungen zurücksetzen",
    [UI_MENU_RESET_DESC] = "Gilt für alle Tabs.",
    [UI_MENU_RESET_CONFIRM] = "Alle Einstellungen auf Standard zurücksetzen?",
    [UI_MENU_RESET_YES] = "Zurücksetzen",
    [UI_MENU_RESET_NO] = "Abbrechen",
    [UI_MENU_OV_FPS] = "%.0f FPS",
    [UI_MENU_OV_FRAME_MS] = "%.1f ms",
    [UI_MENU_OV_GAME_PCT] = "Spiel %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max. %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "FPS",
    [UI_MENU_OV_FRAME_LABEL] = "Bild",
    [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% Low %.0f",
    [UI_MENU_OV_LOW01] = "0,1%% Low %.0f",
    [UI_MENU_OV_GPU] = "GPU",
    [UI_MENU_OV_CPU] = "CPU",
    [UI_MENU_OV_RAM] = "RAM",
    [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperatur",
    [UI_MENU_OV_POWER] = "Leistung",
    [UI_MENU_OV_CLOCK] = "Takt",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "GPU-Bildvorbereitung",
    [UI_MENU_OV_GPU_TIME] = "GPU-Last pro Bild",
    [UI_MENU_OV_PIPE_WAIT] = "Pipeline-Wartezeiten",
    [UI_MENU_OV_SHADER_WAIT] = "Shader-Wartezeiten",
    [UI_MENU_OV_TEX_UPLOADS] = "Textur-Uploads",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%",
    [UI_MENU_OV_FMT_TEMP] = "%.0f °C",
    [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz",
    [UI_MENU_OV_FMT_GB] = "%.1f GB",
    [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "Spiel %.1f GB",
    [UI_MENU_OV_FMT_MS] = "%.2f ms",
    [UI_MENU_OV_PER_FRAME] = "%.1f pro Bild",
    [UI_MENU_OV_WINDOW] = "Fenster",
    [UI_MENU_OV_OUTPUT] = "Spielbild",
    [UI_MENU_OV_SCENE] = "3D-Szene",
    [UI_MENU_OV_UPSCALER] = "3D-Upscaler",
    [UI_MENU_OV_SCALING] = "Skalierung",
    [UI_MENU_OV_LIMIT] = "Bildgrenze",
    [UI_MENU_OV_PRESENT] = "Bildausgabe",
    [UI_MENU_OV_SHOWN] = "Gezeigt",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, Schärfe %d%%",
    [UI_MENU_OV_SCALE_NONE] = "keine (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilinear",
    [UI_MENU_OV_SCALE_DOWN] = "bilinear (FSR vergrößert nur)",
    [UI_MENU_TAB_CHEATS] = "Cheats",
    [UI_MENU_CHEATS_NONE] = "Keine Cheats für diese Spielversion. Die Cheats eines Mods sind eine "
                            "Atmosphère-Cheatdatei in seinem cheats-Ordner, benannt nach dem Build des Spiels: "
                            "mods\\<mod>\\cheats\\%s. Starte das Spiel neu, um sie zu lesen. Für Cheats, die den "
                            "Spielcode ändern, baut sich das Spiel beim Start neu (einige Minuten).",
    [UI_MENU_CHEATS_MOD] = "%s: %d Cheats",
    [UI_MENU_CHEAT_CODE_DESC] = "Ändert den Spielcode. Schaltet sofort.",
    [UI_MENU_CHEAT_KEY_DESC] = "Ändert den Spielcode, solange du %s hältst. Schaltet sofort.",
    [UI_MENU_CHEAT_DATA_DESC] = "Schreibt jedes Bild in den Spielspeicher, solange er an ist.",
    [UI_MENU_CHEAT_MASTER] = "immer an",
    [UI_MENU_CHEAT_MASTER_DESC] = "Der Master-Code der Datei: er ist immer an.",
    [UI_MENU_CHEAT_RESTORE] = "nicht nötig",
    [UI_MENU_CHEAT_RESTORE_DESC] = "Er schreibt nur den Originalcode des Spiels zurück. Das Ausschalten eines Cheats "
                                   "tut das bereits.",
    [UI_MENU_CHEAT_REBUILD] = "nach dem Neubau",
    [UI_MENU_CHEAT_REBUILD_DESC] = "Dieser Cheat ändert den Spielcode und ist neu oder geändert, seit das Spiel "
                                   "gebaut wurde. Das Spiel baut ihn beim nächsten Start ein (einige Minuten), oder "
                                   "verwende Spiel jetzt neu bauen.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "nicht unterstützt",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "Dieser Cheat kann mit dieser Spielversion nicht verwendet werden:",
    [UI_MENU_CHEATS_REBUILD] = "Spiel jetzt neu bauen",
    [UI_MENU_CHEATS_REBUILD_DESC] = "Einige Cheats ändern den Spielcode und sind nicht eingebaut: Sie sind neu oder "
                                    "geändert, oder ihr letzter Neubau ist fehlgeschlagen oder wurde abgebrochen. "
                                    "Schließt das Spiel; das Setup baut sie ein (einige Minuten) und startet das "
                                    "Spiel erneut. Fortschritt seit dem letzten Speichern geht verloren.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "Dieser Mod patcht den Spielcode (exefs) auf eine Weise, die der Port nicht "
                                       "anwenden kann, daher bleibt der ganze Mod aus. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Seine Codepatches (exefs) sind für eine andere Spielversion gemacht.",
    [UI_MENU_MODS_EXEFS_ON] = "Aktive Codepatches: %d Dateien.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Aktive Codepatches: %d Dateien. Sie ersetzen den eigenen Patch %s des Ports, "
                                      "der aus bleibt, solange dieser Mod an ist.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Sein eigener Spielcode (%s) wird nicht geladen: Der Rest des Mods wird verwendet. "
                                  "Schalte den Mod aus, wenn sich das Spiel damit fehlerhaft verhält.",
    [UI_MENU_MODS_PLUGIN_ON] = "Sein Plugin läuft: %d Hooks in den Spielcode.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Sein Plugin %s kann im Port nicht laufen: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "Der ganze Mod bleibt aus. Sein Schalter \"... ohne seinen Code verwenden\" "
                                      "darunter verwendet den Rest davon.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Sein Plugin bleibt diesmal aus: Es startete anders als beim Bau (%s). Das Spiel baut "
                                "es beim nächsten Start neu.",
    [UI_MENU_MODS_WITHOUT_CODE] = "%s ohne seinen Code verwenden",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "Der Mod darüber bringt Code mit, den der Port nicht ausführen kann: eigenen "
                                       "Spielcode (ein subsdk-Plugin oder ein ersetztes main) oder Codepatches "
                                       "(exefs), die der Port nicht anwenden kann. Aus: Der ganze Mod bleibt aus. "
                                       "Ein: Dieser Code wird ausgelassen und der Rest des Mods verwendet: seine "
                                       "RomFS-Dateien, Cheats und die funktionierenden Codepatches. Seine Dateien "
                                       "erwarten womöglich den fehlenden Code; schalte ihn wieder aus, wenn sich das "
                                       "Spiel fehlerhaft verhält. Wirkt beim nächsten Start.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "Für jeden Mod an: mods_without_code = 1 in totk.ini.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u seiner Codepatch-Dateien (exefs) können nicht angewendet werden und werden "
                                   "ausgelassen: Der Rest des Mods wird verwendet. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u seiner Dateien ersetzen die von %s, das weiter unten in der Liste steht.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u Byte seiner Spieldatenänderungen kommen aus %s, das weiter oben in der Liste "
                                     "steht.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u Byte seiner Spieldatenänderungen ersetzen die von %s, das weiter unten in der "
                                    "Liste steht.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u seiner Codepatch-Stellen werden von %s überschrieben, das weiter oben in der "
                                     "Liste steht.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "Er überschreibt %u Codepatch-Stellen von %s, das weiter unten in der Liste steht.",
    // The loading window (loadwin_win.c)
    [UI_LW_STAGE_START] = "Wird vorbereitet",
    [UI_LW_STAGE_GPU] = "Grafik wird gestartet",
    [UI_LW_STAGE_FILES] = "Spieldateien werden vorbereitet",
    [UI_LW_STAGE_SHADERS] = "Shader werden geladen",
    [UI_LW_STAGE_PIPELINES] = "Pipelines werden erstellt",
    [UI_LW_STAGE_GAME] = "Spiel wird gestartet",
    [UI_LW_FAILED] = "Das Spiel wurde beendet",
    [UI_LW_FAILED_HINT] = "Das Protokoll unten nennt den Grund. Kopiere es für einen Fehlerbericht und schließe dann dieses "
                          "Fenster.",
    [UI_LW_VERSION] = "v%s · Spiel %s",
    [UI_LW_COUNT] = "%s von %s",
    [UI_LW_LEFT_ITEMS] = "noch %s",
    [UI_LW_LEFT_SEC] = "noch etwa %d s",
    [UI_LW_LEFT_MIN] = "noch etwa %d min",
    [UI_LW_LEFT_FEW] = "noch wenige Sekunden",
    [UI_LW_ALSO] = "Außerdem: %s",
    [UI_LW_GAME_SEC] = "Das Spiel startet in etwa %d s",
    [UI_LW_GAME_MIN] = "Das Spiel startet in etwa %d min",
    [UI_LW_GAME_SOON] = "Das Spiel startet gleich",
    [UI_LW_ELAPSED] = "Vergangen %d:%02d",
    [UI_LW_DETAILS] = "Details",
    [UI_LW_HIDE] = "Details ausblenden",
    [UI_LW_COPY] = "Protokoll kopieren",
    [UI_LW_COPIED] = "Kopiert",
    [UI_LW_CLOSE] = "Schließen und Spiel beenden",
    [UI_LW_THOUSANDS] = ".",
    [UI_MENU_GROUP_WINDOW] = "Fenster & Bildschirm",
    [UI_MENU_GROUP_FRAMERATE] = "Bildrate",
    [UI_MENU_GROUP_CAMERA] = "Kamera",
    [UI_MENU_GROUP_WORLD] = "Weltqualität & Schatten",
    [UI_MENU_MONITOR_HINT] = "Ihr Bildschirm: %d × %d",
    [UI_MENU_REFRESH_HINT] = "Ihr Bildschirm läuft mit %.0f Hz. Ganzzahlige Teiler sind am flüssigsten (mit FreeSync / G-Sync beliebig).",
    [UI_MENU_RENDER_SIZE_HINT] = "Aktuelle 3D-Rendergröße: %u × %u.",
    [UI_MENU_GROUP_SYSTEM] = "Sprache & System",
    [UI_MENU_GROUP_PORT_FEATURES] = "Port-Funktionen",
    [UI_MENU_GROUP_PROFILES_UPDATES] = "Profile & Updates",
    [UI_MENU_GROUP_GAMEPAD] = "Gamepad",
    [UI_MENU_GROUP_KBM] = "Tastatur & Maus",
    [UI_MENU_GROUP_HIGHFPS] = "Korrekturen für hohe FPS",
    [UI_MENU_SEARCH_HINT] = "Einstellungen, Mods, Cheats suchen...",
    [UI_MENU_SEARCH_ALL] = "Alle",
    [UI_MENU_SEARCH_TAB] = "Bereich",
    [UI_MENU_SEARCH_NONE] = "Keine passenden Einstellungen gefunden.",
    [UI_MENU_SEARCH_AMIIBO_JUMP] = "Amiibo-Bereich öffnen",
    [UI_MENU_RESET_TAB] = "Bereich zurücksetzen",
    [UI_MENU_RESET_TAB_CONFIRM] = "Alle Einstellungen in diesem Bereich auf Standard zurücksetzen?",
    [UI_CONFIG_PLAY] = "Spielen",
    [UI_CONFIG_CLOSE] = "Schließen",
    [UI_CONFIG_RETRY] = "Erneut versuchen",
    [UI_CONFIG_DISCARD] = "Änderungen verwerfen",
    [UI_MENU_MODS_TKMM_TIP] = "Tipp: Zum Zusammenführen kollidierender RomFS-Mods wird TKMM empfohlen.",
    [UI_MENU_MODS_TKMM_CONFLICT] = "RomFS-Konflikte erkannt (%d Paare). Der obere Mod gewinnt. Zum sauberen Zusammenführen TKMM nutzen.",
    [UI_MENU_MODS_ADD_ZIP] = "+ Aus .zip",
    [UI_MENU_MODS_ADD_FOLDER] = "+ Ordner",
    [UI_MENU_MODS_REFRESH] = "Aktualisieren",
    [UI_MENU_MODS_DELETE] = "Löschen",
    [UI_MENU_MODS_DELETE_CONFIRM] = "Mod „%s“ aus dem Mods-Ordner löschen?",
    [UI_MENU_MODS_OVERWRITE_CONFIRM] = "Vorhandene Mod-Ordner ersetzen: %s?",
    [UI_MENU_MODS_INSTALLING] = "Mod wird installiert...",
    [UI_MENU_MODS_INSTALL_OK] = "%d Mod(s) installiert.",
    [UI_MENU_MODS_INSTALL_RESTART] = "%d Mod(s) installiert. Zum Anwenden neu starten.",
    [UI_MENU_MODS_ERR_ARCHIVE] = "Nicht unterstütztes Archivformat. Bitte entpacken oder als .zip speichern.",
    [UI_MENU_MODS_ERR_TKMM] = "Sieht nach einem TKMM/BCML-Paket aus. Bitte zuerst in TKMM zusammenführen.",
    [UI_MENU_MODS_ERR_EMPTY] = "Keine Mod-Ordner (romfs, exefs oder cheats) gefunden.",
    [UI_MENU_MODS_ERR_UNSAFE] = "Archiv enthält unsichere Pfade oder überschreitet Sicherheitsgrenzen.",
    [UI_MENU_MODS_ERR_FAILED] = "Mod konnte nicht installiert werden.",
    [UI_MENU_MODS_MOVE_LOCKED] = "Sortieren ist während der Suche deaktiviert.",
    [UI_MENU_SEARCH_TITLE] = "Suche",
    [UI_MENU_OSK_SPACE] = "Leer",
    [UI_MENU_OSK_DELETE] = "Löschen",
    [UI_MENU_OSK_CLEAR] = "Leeren",
    [UI_MENU_OSK_CANCEL] = "Abbrechen",
    [UI_MENU_OSK_OK] = "OK",
    [UI_MENU_OSK_HINT] = "%s: Eingabe   %s: Löschen   %s: OK",
    [UI_MENU_PAD_HINT] = "%s/%s: Bereich   %s: Suche   %s: Alle/Bereich",
    [UI_MENU_CHEATS_ADD_TXT] = "+ .txt laden",
    [UI_MENU_CHEATS_INSTALL_OK] = "Cheat nach mods/%s kopiert. Neustarten zum Anwenden.",
    [UI_MENU_MODS_ADD] = "+ Mod hinzufügen",
    [UI_MENU_MODS_GAMEBANANA] = "GameBanana",
    [UI_MENU_MODS_GAMEBANANA_DESC] = "Tears-of-the-Kingdom-Mods auf GameBanana durchsuchen (im Browser öffnen).",
    [UI_MENU_MODS_TKMM] = "TKMM",
    [UI_MENU_MODS_TKMM_DESC] = "Tears of the Kingdom Mod Manager zum Zusammenführen von RomFS-Mods (im Browser öffnen).",
    [UI_MENU_GROUP_MODS_ADV] = "Mods & Code",
    [UI_MENU_MODS_REBUILD] = "Automatischer Mod-Neubau",
    [UI_MENU_MODS_REBUILD_DESC] = "Neubau beim Start automatisch öffnen, wenn sich Code-Mods oder Cheats ändern.",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL] = "Code in allen Mods deaktivieren",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC] = "ExeFS-Patches und Plugins in allen Mods überspringen und nur RomFS-Dateien laden.",
    [UI_MENU_TEX_HEAP_EXTRA] = "Zusätzlicher Textur-Heap",
    [UI_MENU_TEX_HEAP_EXTRA_DESC] = "Zusätzlicher Speicher für große HD-Texturpakete (MiB).",
    [UI_MENU_AUDIO_PREFILL] = "Audiopuffer",
    [UI_MENU_AUDIO_PREFILL_DESC] = "Anfängliche Audiopufferung in Millisekunden. Bei Knistern erhöhen.",
    [UI_MENU_PAD_BACKGROUND] = "Gamepad im Hintergrund",
    [UI_MENU_PAD_BACKGROUND_DESC] = "Gamepad auch ohne Fensterfokus auslesen. Automatisch unter Steam aus.",
    [UI_MENU_PCORE] = "P-Kerne bevorzugen",
    [UI_MENU_PCORE_DESC] = "Haupt- und Render-Threads auf Hybrid-CPUs auf Performance-Kernen halten.",
    [UI_MENU_CONSOLE] = "Konsolenfenster anzeigen",
    [UI_MENU_CONSOLE_DESC] = "Log-Konsole unter Windows statt des Ladefensters anzeigen.",
    [UI_MENU_ADDR_REPORT] = "GPU-Adresskarte bei Absturz",
    [UI_MENU_ADDR_REPORT_DESC] = "GPU-Buffer-Adressen zur Diagnose von Device-Lost-Abstürzen (-4) erfassen.",
    [UI_LW_REPORT] = "Bericht speichern (.zip)",
    [UI_LW_REPORT_SAVED] = "Gespeichert",
    [UI_LW_OLD_ADRENO_DRIVER] = "Der Grafiktreiber dieses Snapdragon-PCs ist zu alt: Das Bild kann fehlerhaft sein und der Bildschirm einfrieren. Installiere den Qualcomm-Grafiktreiber 31.0.121.0 oder neuer.\n\nSetze adreno_driver_warning = 0 in totk.ini, um diese Meldung auszublenden.",
    [UI_MENU_BUG_REPORT] = "Fehlerbericht (.zip)",
    [UI_MENU_BUG_REPORT_DESC] = "Packt Log, totk.ini, Version, Hardware und Mod-Namen nach logs/ (ohne Spielstände oder Keys).",
    [UI_MENU_BUG_REPORT_DONE] = "Gespeichert",
    [UI_CRASH_MODS_NOTE] = "(%d Mod(s) aktiv — in totk-config → Mods testweise deaktivieren.)",
    [UI_CRASH_DEVICE_LOST_HEAD] = "Grafikgerät verloren (-4)",
    [UI_CRASH_DEVICE_LOST_ADVICE] = "GPU-Treiber aktualisieren, OBS beenden oder Fensteraufnahme nutzen, Overlays und Übertaktung abschalten.",
    [UI_CRASH_VRAM_OOM_HEAD] = "Zu wenig Grafikspeicher (-2)",
    [UI_CRASH_VRAM_OOM_ADVICE] = "In totk-config → Erweitert „ASTC zu BC3 komprimieren“ (astc_bc = 1) aktivieren, Auflösung/Schatten senken und Texturpakete testen.",
    [UI_CRASH_RAM_OOM_HEAD] = "Zu wenig Arbeitsspeicher",
    [UI_CRASH_RAM_OOM_ADVICE] = "Andere Programme schließen und die Windows-Auslagerungsdatei auf Automatisch oder mindestens 16 GB stellen.",
    [UI_CRASH_GPU_DRIVER_HEAD] = "Grafiktreiber abgestürzt",
    [UI_CRASH_GPU_DRIVER_ADVICE] = "GPU-Treiber aktualisieren, shader-cache und pipeline-cache löschen und Vulkan-Overlays deaktivieren.",
    [UI_CRASH_NO_VULKAN_HEAD] = "Grafik-Startfehler",
    [UI_CRASH_NO_VULKAN_ADVICE] = "Kein nutzbares Vulkan-1.3-Gerät gefunden. Treiber aktualisieren und GPU in totk-config → Bildschirm prüfen.",
    [UI_CRASH_GAME_FILES_HEAD] = "Spieldateien fehlen oder beschädigt",
    [UI_CRASH_GAME_FILES_ADVICE] = "Spiel über TotK-Setup aus einem sauberen Dump erneut erstellen.",
    [UI_CRASH_MODS_HEAD] = "Mod- oder Plugin-Fehler",
    [UI_CRASH_MODS_ADVICE] = "Mods in totk-config → Mods deaktivieren; konfliktbehaftete RomFS-Mods mit TKMM zusammenführen.",
    [UI_CRASH_PROFILE_BUSY_HEAD] = "Profil wird bereits verwendet",
    [UI_CRASH_PROFILE_BUSY_ADVICE] = "Anderes totk.exe-Fenster schließen oder ein anderes Profil wählen.",
    [UI_CRASH_SAVE_ACCESS_HEAD] = "Spielstände nicht beschreibbar",
    [UI_CRASH_SAVE_ACCESS_ADVICE] = "Speicherplatz prüfen, Spiel aus OneDrive/Program Files verschieben und Antivirus-Ausnahme hinzufügen.",
    [UI_CRASH_CPU_HEAD] = "CPU-Befehle nicht unterstützt",
    [UI_CRASH_CPU_ADVICE] = "Spiel auf diesem PC mit TotK-Setup neu bauen.",
    [UI_CRASH_INTERNAL_HEAD] = "TotK Recomp unerwartet beendet",
    [UI_CRASH_INTERNAL_ADVICE] = "Spielstände sind sicher. Klicke „Bericht speichern (.zip)“ und hänge ihn an ein GitHub-Issue an.",
