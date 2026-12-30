// Dutch UI strings included into text_nl[] in runtime/ui_text.c.
    SWKBD("Tekstinvoer", "Voer een naam in", "Paard", "OK", "Annuleren", "Controller: A = OK, B = Annuleren"),

    [UI_MENU_TITLE] = "Instellingen",
    [UI_MENU_TAB_SCREEN] = "Scherm",
    [UI_MENU_TAB_GAME] = "Spel",
    [UI_MENU_TAB_MODS] = "Mods",
    [UI_MENU_TAB_SOUND] = "Geluid",
    [UI_MENU_TAB_CONTROLS] = "Besturing",
    [UI_MENU_TAB_AMIIBO] = "Amiibo",
    [UI_MENU_TAB_ADVANCED] = "Geavanceerd",
    [UI_MENU_CONTINUE] = "Doorgaan",
    [UI_MENU_QUIT] = "Spel afsluiten",
    [UI_MENU_ON] = "Aan",
    [UI_MENU_OFF] = "Uit",
    [UI_MENU_AUTO] = "Automatisch",
    [UI_MENU_DEFAULT_MARK] = "standaard",
    [UI_MENU_AFTER_RESTART] = "na herstart",
    [UI_MENU_SET_BY_ENV] = "ingesteld door omgevingsvariabele",
    [UI_MENU_SAVE_FAILED] = "instellingen konden niet worden opgeslagen",
    [UI_MENU_VERSION] = "TotK Recomp %s, spel %s",
    [UI_MENU_UPDATES] = "Updates",
    [UI_MENU_UPDATE_DESC] = "Zoek naar een nieuwe versie van TotK Recomp en kies een updatekanaal.",
    [UI_MENU_UPDATE_CHECK] = "Zoeken naar updates",
    [UI_MENU_UPDATE_STABLE] = "Stabiel",
    [UI_MENU_UPDATE_PREVIEW] = "Preview",
    [UI_MENU_UPDATE_CHECKING] = "Zoeken naar updates...",
    [UI_MENU_UPDATE_CURRENT] = "Je hebt de nieuwste versie.",
    [UI_MENU_UPDATE_AVAILABLE] = "Update beschikbaar: %s",
    [UI_MENU_UPDATE_FAILED] = "Update mislukt. Controleer je verbinding en probeer het opnieuw.",
    [UI_MENU_UPDATE_INSTALL] = "Bijwerken",
    [UI_MENU_UPDATE_WARNING] = "Sla eerst je spel op. Het spel sluit zodra de download klaar is.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Downloaden...",
    [UI_MENU_UPDATE_NOTES] = "Wat is er nieuw",
    [UI_MENU_FULLSCREEN] = "Volledig scherm",
    [UI_MENU_FULLSCREEN_DESC] = "Het spel vult het scherm; F11 schakelt het om.",
    [UI_MENU_WINDOW_SIZE] = "Venstergrootte",
    [UI_MENU_WINDOW_SIZE_DESC] = "Grootte van het spelvenster buiten volledig scherm.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Aangepast",
    [UI_MENU_PRESENT] = "Weergave",
    [UI_MENU_PRESENT_DESC] = "Hoe voltooide beelden het scherm bereiken.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox",
    [UI_MENU_PRESENT_VSYNC] = "VSync",
    [UI_MENU_PRESENT_IMMEDIATE] = "Direct",
    [UI_MENU_PRESENT_IN_USE] = "in gebruik: %s",
    [UI_MENU_GPU] = "Videokaart",
    [UI_MENU_GPU_DESC] = "Het Vulkan-apparaat dat het spel tekent.",
    [UI_MENU_GPU_AUTO] = "Automatisch",
    [UI_MENU_PERF_OVERLAY] = "Prestatieweergave",
    [UI_MENU_PERF_OVERLAY_DESC] = "Beelden per seconde rechtsboven. Volledig voegt beeldtijden met een grafiek toe, "
                                  "CPU-, GPU- en geheugenbelasting, temperaturen en de wachttijden van de "
                                  "renderthread. F10 wisselt de modi.",
    [UI_MENU_PERF_OFF] = "Uit",
    [UI_MENU_PERF_FPS] = "FPS",
    [UI_MENU_PERF_FULL] = "Volledig",
    [UI_PERF_LINE_FPS] = "%.0f fps",
    [UI_PERF_LINE_FPS_GEN] = "%.0f fps getekend, %.0f getoond",
    [UI_MENU_GRAPHICS] = "Beeld",
    [UI_MENU_OUTPUT_RES] = "Spelresolutie",
    [UI_MENU_OUTPUT_RES_DESC] = "De grootte waarin het spel zijn beeld en interface tekent. Boven 1920 x 1080 heeft "
                                "het spel meer videogeheugen en GPU-tijd nodig. Een breder formaat (21:9) verbreedt "
                                "het zicht van de camera en zet de HUD in de hoeken van het scherm; een hoger formaat "
                                "(16:10, Steam Deck) zet hem aan de boven- en onderrand.",
    [UI_MENU_HUD_WIDTH] = "HUD-breedte",
    [UI_MENU_HUD_WIDTH_DESC] = "Op een scherm breder dan 16:9: hoe ver de linker- en rechterkant van de HUD uit "
                               "elkaar staan. Volledig scherm zet ze aan de randen van het scherm; 21:9 of 16:9 houdt "
                               "de HUD binnen het midden van een scherm met die vorm. Een ontbrekende indeling wordt "
                               "op de achtergrond gemaakt en na een herstart gebruikt.",
    [UI_MENU_HUD_WIDTH_FULL] = "Volledig scherm",
    [UI_MENU_RENDER_SCALE] = "3D-renderschaal",
    [UI_MENU_RENDER_SCALE_DESC] = "Grootte van de 3D-scène ten opzichte van de spelresolutie; de FSR van het spel "
                                  "schaalt hem naar die grootte. Boven 100 % worden kartelranden gladder "
                                  "(supersampling) tegen hoge GPU-kosten.",
    [UI_MENU_RENDER_SCALE_GAME] = "Spel (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Dynamische resolutie",
    [UI_MENU_DYNAMIC_RES_DESC] = "Laat het spel de 3D-scène verlagen naar 90 of 80 %. Het oordeelt op basis van een "
                                 "schatting voor de Switch die je GPU negeert, dus brede scènes zakken zelfs op een "
                                 "snelle pc. Uit houdt de renderschaal.",
    [UI_MENU_UPSCALER] = "Schalen naar het venster",
    [UI_MENU_UPSCALER_DESC] = "Hoe het beeld wordt geschaald als het venster groter is dan de spelresolutie. FSR "
                              "houdt randen en details scherper dan bilineair.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1",
    [UI_MENU_UPSCALER_BILINEAR] = "Bilineair",
    [UI_MENU_ASPECT] = "Beeldverhouding",
    [UI_MENU_ASPECT_DESC] = "Als de vorm van het venster afwijkt van die van de spelresolutie (een 16:9-beeld op een "
                            "21:9-scherm): de vorm behouden met zwarte balken, of het beeld over het venster "
                            "uitrekken.",
    [UI_MENU_ASPECT_FIT] = "Zwarte balken",
    [UI_MENU_ASPECT_STRETCH] = "Uitrekken",
    [UI_MENU_MOVIE_ASPECT] = "Filmvorm",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Als de spelresolutie niet 16:9 is: de eigen vorm van de tussenfilmpjes behouden "
                                  "met zwarte balken, of ze over het hele beeld uitrekken. Werkt vanaf het volgende "
                                  "filmpje.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Zwarte balken",
    [UI_MENU_MOVIE_ASPECT_STRETCH] = "Uitrekken",
    [UI_MENU_FOV] = "Gezichtsveld",
    [UI_MENU_FOV_DESC] = "Hoeveel van de wereld de camera toont, in procenten van dat van het spel. Alleen spelversie "
                         "1.4.3.",
    [UI_MENU_VERT_PLUS] = "16:9-breedte behouden",
    [UI_MENU_VERT_PLUS_DESC] = "Op schermen die smaller zijn dan 16:9 (Steam Deck, 16:10, 4:3) toont de camera dezelfde breedte van de wereld als bij 16:9, en meer erboven en eronder. Geen effect bij 16:9 of breder.",
    [UI_MENU_SHADOW_RES] = "Grootte van de schaduwkaart",
    [UI_MENU_SHADOW_RES_DESC] = "Grootte van de schaduwkaart van de zon. De grootte van het spel verandert met het "
                                "zicht, tot ongeveer 400 dicht bij de grond, waardoor bladschaduwen blokkerig ogen en "
                                "verspringen; een vaste grootte houdt ze stil en scherper. Boven 1024 kosten de "
                                "schaduwen meer GPU-tijd en videogeheugen.",
    [UI_MENU_SHADOW_RES_GAME] = "Spel (wisselend)",
    [UI_MENU_ANISO] = "Textuurfiltering",
    [UI_MENU_ANISO_DESC] = "Anisotrope filtering van oppervlaktetexturen: grond, wegen en muren onder een schuine "
                           "hoek blijven tot in de verte scherp in plaats van te vervagen. Spel: het niveau dat het "
                           "spel vraagt, zoals op de Switch.",
    [UI_MENU_ANISO_GAME] = "Spel",
    [UI_MENU_LOD_STEADY] = "Stabiel detail bij belasting",
    [UI_MENU_LOD_STEADY_DESC] = "Slaat de regeling van het spel over die model- en textuurdetail verlaagt als de "
                                "beeldsnelheid daalt, zoals de emulatormod Disable LOD Quality Reduction doet. "
                                "Spelversies 1.1.0, 1.2.1 en 1.4.3. Laat het uit op zwakke pc's: daar houdt deze verlaging "
                                "de beeldsnelheid op peil.",
    [UI_MENU_SHARPNESS] = "FSR-scherpte",
    [UI_MENU_SHARPNESS_DESC] = "Verscherpen na FSR-schaling; 0 zet het uit.",
    [UI_MENU_COLOR] = "Kleur",
    [UI_MENU_COLOR_PRESET] = "Kleurprofiel",
    [UI_MENU_COLOR_PRESET_DESC] = "Stelt de vier waarden hieronder in. Levendig: meer contrast en verzadiging, "
                                  "schaduwen iets lichter (voor OLED-schermen). Helderheid: iets meer contrast, "
                                  "verzadiging en helderheid. Een waarde wijzigen maakt het profiel Aangepast. De HUD "
                                  "verandert mee met het beeld; dit menu niet.",
    [UI_MENU_COLOR_DEFAULT] = "Van het spel",
    [UI_MENU_COLOR_VIVID] = "Levendig (OLED)",
    [UI_MENU_COLOR_CLARITY] = "Helder",
    [UI_MENU_COLOR_CUSTOM] = "Aangepast",
    [UI_MENU_COLOR_BRIGHTNESS] = "Helderheid",
    [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Wordt bij elke kleur opgeteld; 0 laat haar ongewijzigd.",
    [UI_MENU_COLOR_CONTRAST] = "Contrast",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Duwt kleuren weg van middengrijs (boven 100 %) of ernaartoe; 100 % laat ze "
                                    "ongewijzigd.",
    [UI_MENU_COLOR_SATURATION] = "Verzadiging",
    [UI_MENU_COLOR_SATURATION_DESC] = "Kleursterkte ten opzichte van grijs; 100 % laat haar ongewijzigd.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Onder 1 worden donkere en middentonen lichter, boven 1 donkerder; 1 laat ze "
                                 "ongewijzigd.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "HDR-uitvoer",
    [UI_MENU_HDR_DESC] = "Felle hooglichten op een HDR-scherm. Vereist HDR aan in Windows (\"HDR gebruiken\") of een "
                         "Wayland-compositor met kleurbeheer; anders blijft het beeld SDR. Werkt na een herstart. Het "
                         "kleurprofiel hierboven is voor SDR en wordt in HDR niet gebruikt.",
    [UI_MENU_HDR_PEAK] = "Piekhelderheid",
    [UI_MENU_HDR_PEAK_DESC] = "De piek van je scherm in nits; de felste hooglichten stoppen daar.",
    [UI_MENU_HDR_GAME] = "Spelhelderheid",
    [UI_MENU_HDR_GAME_DESC] = "Nits van het wit van het beeld (papierwit). 203 is de HDR-referentie; verhoog het in "
                              "een lichte kamer.",
    [UI_MENU_HDR_UI] = "Helderheid van HUD en menu",
    [UI_MENU_HDR_UI_DESC] = "Nits van het wit van de HUD en dit menu.",
    [UI_MENU_HDR_HUE] = "Tintcorrectie hooglichten",
    [UI_MENU_HDR_HUE_DESC] = "Felle kleuren zoals vuur en vonken neigen naar wit, zoals in het eigen SDR-beeld van "
                             "het spel, passend bij het licht dat ze verspreiden; 0 houdt ze volledig verzadigd.",
    [UI_MENU_SHADOW_SCALE] = "Schaduwresolutie",
    [UI_MENU_SHADOW_SCALE_DESC] = "Tekent de schaduwkaarten van de zon per zijde zoveel keer groter dan de 960x960 "
                                  "van het spel: scherpere schaduwranden en bladschaduwen. Werkt bij de volgende "
                                  "start.",
    [UI_MENU_PCSS] = "Zachte schaduwen",
    [UI_MENU_PCSS_DESC] = "Zonneschaduwen scherp waar een voorwerp de grond raakt en zachter naarmate de schaduw "
                          "verder valt (PCSS). 0 houdt het filter van het spel. Werkt bij de volgende start.",
    [UI_MENU_CONTACT_SHADOWS] = "Contactschaduwen",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Kleine zonneschaduwen die de schaduwkaarten missen: bij voeten, onder stenen, "
                                     "in gras en plooien. Na de belichting op het scherm berekend. Werkt bij de "
                                     "volgende start.",
    [UI_MENU_SHADOW_RANGE] = "Bereik van schaduwcascades",
    [UI_MENU_SHADOW_RANGE_DESC] = "Verlegt de stappen waar schaduwen zachter worden (in het spel 20, 40, 80 en 160 m) "
                                  "verder weg. Spreidt de schaduwkaart over meer grond: verhoog de schaduwresolutie "
                                  "mee. Werkt bij de volgende start.",
    [UI_MENU_GRASS_RANGE] = "Grasbereik",
    [UI_MENU_GRASS_RANGE_DESC] = "Hoe ver rond de camera gras groeit (in het spel: 62,5 m). Hoger houdt het gras in "
                                 "weiden verder weg zichtbaar in plaats van het pas vlak voor je te laten opgroeien; "
                                 "lager tekent er minder van. In spelversie 1.4.3 schuift het ook de plek op waar "
                                 "grassprieten verschijnen: ze reiken de wortel van de waarde verder (twee keer zo ver "
                                 "bij 400 %), en hoge waarden tekenen meer ver gras, wat CPU- en GPU-tijd kost. Werkt "
                                 "bij de volgende start.",
    [UI_MENU_GRASS_FADE] = "Gras geleidelijk tonen",
    [UI_MENU_GRASS_FADE_DESC] = "Gras dichtbij, bloemen en kleine stenen verschijnen geleidelijk als je dichterbij "
                                "komt. In het spel verschijnen ze plotseling. Alleen voor spelversie 1.4.3.",
    [UI_MENU_DRAW_DISTANCE] = "Tekenafstand",
    [UI_MENU_DRAW_DISTANCE_DESC] = "Hoe ver het spel statische decor (terreinobjecten, bomen, rotsen, ruïnes, grotten) laadt. "
                                   "Hoger schaalt de weergave- en laadradius (1,20x, 1,35x, 1,50x) en verbreeft de "
                                   "middelste LOD-band (50 -> 60, 70, 80 m). Weergaveradius max 1000 m; laadradius "
                                   "min. 20 m erbij en max 1050 m. Werkt bij de volgende start.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Subtiel (1,20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Gebalanceerd (1,35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Uitgebreid (1,50x)",
    [UI_MENU_DLSS_PRESET] = "DLSS-model",
    [UI_MENU_DLSS_PRESET_DESC] = "Welk DLSS-model draait. Automatisch volgt het advies van NVIDIA per modus: K voor "
                                 "DLAA, Kwaliteit en Gebalanceerd, M voor Prestaties, L voor Ultraprestaties. J: iets "
                                 "minder ghosting achter bewegende personages, iets meer flikkering. K: het scherpste "
                                 "model in elke modus. M: het nieuwste model van NVIDIA, stabieler, kost meer op RTX "
                                 "20- en 30-kaarten. L: het model dat NVIDIA afstemt op Ultraprestaties. Werkt "
                                 "meteen.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatisch",
    [UI_MENU_DLSS_PRESET_K] = "K (scherpst)",
    [UI_MENU_DLSS_PRESET_J] = "J (minder ghosting)",
    [UI_MENU_DLSS_PRESET_M] = "M (stabielst, trager)",
    [UI_MENU_DLSS_PRESET_L] = "L (voor Ultraprestaties)",
    [UI_MENU_DLSS_CHARS] = "DLSS-sporen van personages",
    [UI_MENU_DLSS_CHARS_DESC] = "Vermindert de vage sporen achter bewegende personages, dieren en wat ze vasthouden: "
                                "DLSS neemt daar minder over van de vorige beelden. Een sterkere stand verwijdert "
                                "meer van de sporen en laat die randen iets minder glad. Werkt meteen.",
    [UI_MENU_DLSS_CHARS_OFF] = "Uit",
    [UI_MENU_DLSS_CHARS_LIGHT] = "Licht",
    [UI_MENU_DLSS_CHARS_MEDIUM] = "Gemiddeld",
    [UI_MENU_DLSS_CHARS_FULL] = "Volledig",
    [UI_MENU_DLSS] = "Upscalingmodus",
    [UI_MENU_DLSS_DESC] = "Native verzacht de randen van de 3D-scène op volledige resolutie. Kwaliteit, Gebalanceerd, "
                          "Prestaties en Ultraprestaties tekenen hem op 67, 58, 50 en 33 % van die resolutie en laten "
                          "de upscaler (DLSS of FSR 3.1) hem opschalen, wat GPU-tijd bespaart; ze vervangen de "
                          "3D-renderschaal. Werkt meteen.",
    [UI_MENU_DLSS_DLAA] = "Native",
    [UI_MENU_DLSS_QUALITY] = "Kwaliteit",
    [UI_MENU_DLSS_BALANCED] = "Gebalanceerd",
    [UI_MENU_DLSS_PERFORMANCE] = "Prestaties",
    [UI_MENU_DLSS_ULTRA] = "Ultraprestaties",
    [UI_MENU_FXAA] = "Anti-aliasing van het spel (FXAA)",
    [UI_MENU_FXAA_DESC] = "De eigen FXAA-randverzachting van het spel. Ze maakt fijne details iets vager; met DLAA is "
                          "ze niet nodig.",
    [UI_MENU_REFLEX] = "Lage latentie",
    [UI_MENU_REFLEX_DESC] = "Verlaagt de systeemlatentie. Aan gebruikt NVIDIA Reflex (VK_NV_low_latency2); Aan + Boost houdt bovendien de klokfrequenties van de NVIDIA-GPU hoog in scènes die door de CPU beperkt zijn. Automatisch gebruikt Reflex op NVIDIA en AMD Anti-Lag 2 (VK_AMD_anti_lag) op AMD. Geldt na een herstart.",
    [UI_MENU_REFLEX_AUTO] = "Automatisch",
    [UI_MENU_REFLEX_OFF] = "Uit",
    [UI_MENU_REFLEX_ON] = "Aan",
    [UI_MENU_REFLEX_BOOST] = "Aan + Boost",
    [UI_MENU_SCENE_UPSCALER] = "Upscaler 3D-scène",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Een temporele upscaler voor de 3D-scène: gladdere randen en minder flikkering, "
                                    "en in een modus onder Native tekent hij de scène kleiner en schaalt hem op, wat "
                                    "GPU-tijd bespaart. NVIDIA DLSS vereist een NVIDIA RTX-GPU en " DLSS_FILE " naast "
                                    EXE_FILE "; AMD FSR 3.1 draait op elke GPU. Uit houdt de eigen schaling en FXAA "
                                    "van het spel. De HUD blijft onaangeroerd; de schaling en scherpte hierboven "
                                    "passen het spelbeeld nog steeds aan het venster aan. Werkt na een herstart.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "Uit",
    [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: vereist een NVIDIA RTX-GPU",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: " DLSS_FILE " ontbreekt",
    [UI_MENU_FSR_SHARPNESS] = "FSR-scherpte",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Verscherping van de 3D-scène na AMD FSR 3.1 of FSR 4; 0 schakelt het uit.",
    [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: niet beschikbaar voor deze GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: de FSR-bibliotheken van AMD ontbreken",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: alleen op Windows",
    [UI_MENU_SCENE_UPSCALER_XESS] = "Intel XeSS",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_GPU] = "XeSS: niet beschikbaar voor deze GPU",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_DLL] = "XeSS: libxess.dll ontbreekt",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_OS] = "XeSS: alleen op Windows",
    [UI_MENU_FPS_LIMIT] = "Beeldsnelheidslimiet",
    [UI_MENU_FPS_LIMIT_DESC] = "Het hoogste aantal beelden per seconde dat het spel tekent. Boven 60 is experimenteel "
                               "en vereist \"Spelsnelheid volgt de klok\".",
    [UI_MENU_FPS_30] = "30 FPS",
    [UI_MENU_FPS_40] = "40 FPS",
    [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS",
    [UI_MENU_FPS_72] = "72 FPS",
    [UI_MENU_FPS_80] = "80 FPS",
    [UI_MENU_FPS_90] = "90 FPS",
    [UI_MENU_FPS_120] = "120 FPS",
    [UI_MENU_FPS_144] = "144 FPS",
    [UI_MENU_FPS_DISPLAY] = "Monitorfrequentie",
    [UI_MENU_FPS_DISPLAY_HZ] = "Monitorfrequentie (%.0f Hz)",
    [UI_MENU_FRAME_QUEUE] = "Beeldwachtrij",
    [UI_MENU_FRAME_QUEUE_DESC] = "Het spel begint aan een beeld terwijl het vorige op zijn beurt op het scherm wacht: "
                                 "veel minder overgeslagen beelden bij de limiet, tot één beeld meer "
                                 "invoervertraging. Werkt meteen.",
    [UI_MENU_FRAME_GEN] = "Beeldgeneratie",
    [UI_MENU_FRAME_GEN_OFF] = "Uit",
    [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Een gegenereerd beeld tussen elke twee die het spel tekent: twee keer zoveel beelden "
                               "op het scherm, het spel op de helft van de beeldlimiet en de besturing ongeveer een "
                               "half beeld later. Voor schermen van 120 Hz en meer. Niet met HDR. Werkt meteen.",
    [UI_MENU_REALTIME] = "Spelsnelheid volgt de klok",
    [UI_MENU_REALTIME_DESC] = "Laat het spel in echte tijd lopen, zodat een traag beeld het spel niet vertraagt.",
    [UI_MENU_CLOTH_REALTIME] = "Stof op de klok",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Laat ook stof en haar in echte tijd lopen.",
    [UI_MENU_HIGHFPS_FIX] = "Correcties voor hoge beeldsnelheid",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corrigeert natuurkunde die boven 30 beelden per seconde misgaat, en voorwerpen die "
                                 "boven 60 doorzichtig of onzichtbaar blijven.",
    [UI_MENU_CLIMB_FIX] = "Correctie klimsnelheid",
    [UI_MENU_CLIMB_FIX_DESC] = "Houdt klimmen tegen muren en ladders op volle snelheid boven 60 beelden per seconde, "
                               "zodat Link de top bereikt.",
    [UI_MENU_GAME_LANG] = "Taal van het spel",
    [UI_MENU_GAME_LANG_DESC] = "Taal van de teksten en stemmen van het spel.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatisch",
    [UI_MENU_OPERATION_MODE] = "Consolemodus",
    [UI_MENU_OPERATION_MODE_DESC] = "Of het spel denkt dat het in tv- of handheldmodus draait.",
    [UI_MENU_MODE_DOCKED] = "Tv-modus",
    [UI_MENU_MODE_HANDHELD] = "Handheld",
    [UI_MENU_ASSUME_FOCUS] = "Op de achtergrond doorlopen",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Aan (standaard): het spel loopt door terwijl je in een ander venster bent, en het "
                                  "toetsenbord blijft stil tot het venster weer voorop staat. Uit: het pauzeert als "
                                  "zijn venster de focus verliest, zoals op de Switch bij het indrukken van Home; een "
                                  "zo onderbroken laadactie kan voorgoed vastlopen.",
    [UI_MENU_SAVE_PROFILE] = "Opslagprofiel", [UI_MENU_PLAYER] = "Speler %d",
    [UI_MENU_SAVE_PROFILE_DESC] = "Elke speler heeft eigen opgeslagen spellen, snelle opslag en speeltijd. Bij het wisselen start het spel opnieuw.",
    [UI_MENU_PLAY_TIME] = "Speeltijd",
    [UI_MENU_PLAY_TIME_DESC] = "Tijd in het spel over alle sessies, geteld zolang het spelvenster de focus heeft en "
                               "het spel beelden tekent. Bewaard in playtime.txt in de profielmap, naast de "
                               "opslagbestanden.",
    [UI_MENU_PLAY_TIME_HM] = "%llu u %02u min",
    [UI_MENU_PLAY_TIME_SESSION] = "deze sessie: %s",
    [UI_MENU_MODS_BUILTIN] = "Ingebouwd in de port",
    [UI_MENU_MODS_INSTALLED] = "Geïnstalleerde mods",
    [UI_MENU_MODS_NONE] = "Nog geen mods. Pak een mod uit in de map mods, één map per mod met de romfs-map erin, en "
                          "start het spel opnieuw. TKMM kan zijn samengevoegde mods daar ook naar een map exporteren.",
    [UI_MENU_MODS_OPEN] = "Modsmap openen",
    [UI_MENU_MODS_OPEN_DESC] = "Toont de map waaruit het spel mods laadt. Hij wordt aangemaakt als hij ontbreekt.",
    [UI_MENU_MODS_ROW_DESC] = "Vervangen spelbestanden: %u. Nieuwe bestanden: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u van zijn bestanden komen van %s, dat hoger in de lijst staat.",
    [UI_MENU_MODS_MOVE_HINT] = "De bovenste knop of Ctrl+Omhoog verplaatst hem omhoog, de linkerknop of Ctrl+Omlaag "
                               "omlaag. Als twee mods hetzelfde bestand wijzigen, wint de bovenste. Wijzigingen "
                               "werken na een herstart.",
    [UI_MENU_MODS_EMPTY] = "Deze map bevat geen romfs-, exefs- of cheats-bestanden.",
    [UI_MENU_MODS_SUBSDK] = "Deze mod brengt eigen spelcode mee (een subsdk-plug-in of een vervangen main). De port "
                            "kan geen codemodules laden, dus de hele mod blijft uit.",
    [UI_MENU_MODS_EXEFS_LATER] = "Deze mod past de spelcode aan (exefs). Het spel bouwt de patches in bij de volgende "
                                 "start (een herbouw van enkele minuten); tot dan blijft de hele mod uit.",
    [UI_MENU_MODS_CHEATS] = "Cheats: %d. Zet ze aan op het tabblad Cheats.",
    [UI_MENU_MODS_CHEATS_FILE] = "Cheats voor deze spelversie worden bij de start gelezen uit cheats\\%s in deze mod.",
    [UI_MENU_MODS_BAD_NAME] = "De mapnaam bevat |, dat de modlijst tussen namen gebruikt. Hernoem de map.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u van zijn bestanden zijn gemaakt voor een andere spelversie en worden "
                                   "weggelaten. Zoek een versie van deze mod voor jouw spelversie.",
    [UI_MENU_MODS_UNUSED] = "niet gebruikt",
    [UI_MENU_MODS_FPS60] = "60 FPS-patch",
    [UI_MENU_MODS_FPS60_DESC] = "De eigen patch van de port voor 60 beelden per seconde. Stel hem in met de "
                                "beeldsnelheidslimiet op het tabblad Spel.",
    [UI_MENU_MODS_RES] = "Resolutiepatch",
    [UI_MENU_MODS_RES_DESC] = "De eigen patch van de port voor resoluties boven 1080p. Stel hem in met de "
                              "spelresolutie op het tabblad Scherm.",
    [UI_MENU_MODS_QUICKMENU] = "Correctie snelmenu",
    [UI_MENU_MODS_QUICKMENU_DESC] = "De correctie van de port voor de zwarte achtergrond van de wapen-, schild- en "
                                    "materiaalmenu's bij 60 FPS.",
    [UI_MENU_VOLUME] = "Volume",
    [UI_MENU_VOLUME_DESC] = "Hoofdvolume van het spel.",
    [UI_MENU_VOLUME_MUSIC] = "Muziekvolume",
    [UI_MENU_VOLUME_MUSIC_DESC] = "Volume van de achtergrondmuziek.",
    [UI_MENU_VOLUME_SFX] = "Effectenvolume",
    [UI_MENU_VOLUME_SFX_DESC] = "Volume van de geluidseffecten.",
    [UI_MENU_VOLUME_VOICE] = "Stemvolume",
    [UI_MENU_VOLUME_VOICE_DESC] = "Volume van de stemmen van personages.",
    [UI_MENU_AUDIO_CHANNELS] = "Luidsprekers",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Stereo- of 5.1-surrounduitvoer. Automatisch kiest 5.1 als de "
                                    "luidsprekerinstelling van Windows zes of meer kanalen heeft. Werkt na een "
                                    "herstart.",
    [UI_MENU_CHANNELS_AUTO] = "Automatisch",
    [UI_MENU_CHANNELS_STEREO] = "Stereo",
    [UI_MENU_CHANNELS_51] = "5.1 surround",
    [UI_MENU_AUDIO_DEVICE] = "Uitvoerapparaat",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Waar het geluid speelt. Systeemstandaard volgt het standaardapparaat van Windows. "
                                  "Een gekozen apparaat dat is losgekoppeld, valt terug op de systeemstandaard tot "
                                  "het er weer is. Werkt meteen.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "Systeemstandaard",
    [UI_MENU_MOTION] = "Bewegingsbesturing",
    [UI_MENU_MOTION_DESC] = "Richten met de gyroscoop van de controller.",
    [UI_MENU_GYRO_CALIBRATION] = "Kalibratie gyroafwijking",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Trekt de rustdrift van de controller af, gemeten met de kalibratierij "
                                      "hieronder. De gemeten waarden blijven bewaard als dit uit staat.",
    [UI_MENU_GYRO_CALIBRATE] = "Gyro kalibreren",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Meet de rustdrift van de gyroscoop en verwijdert die. Leg de controller neer of "
                                    "houd hem twee seconden stil.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Kalibreren...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, gekalibreerd",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Kalibratie mislukt",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "Controller bewogen: houd hem stil en probeer opnieuw",
    [UI_MENU_GYRO_AUTO_BIAS] = "Gyrodrift leren in rust",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Leert de drift die in de gyro overblijft wanneer de controller stil op een tafel "
                                    "ligt, en trekt die af. Voor een boogrichting die zelfs na kalibratie langzaam "
                                    "wegglijdt. Van een controller in de hand wordt niet geleerd. Experimenteel.",
    [UI_MENU_RUMBLE_STRENGTH] = "Trilsterkte",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "Hoe sterk de controller trilt.",
    [UI_MENU_RUMBLE_CURVE] = "Trilcurve",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Lagere waarden maken zwak trillen sterker.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Triggertrilling (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Laat ook de triggers van een Xbox-controller trillen.",
    [UI_MENU_PERF_OVERLAY_PAD] = "Sneltoets prestatie-overlay",
    [UI_MENU_PERF_OVERLAY_PAD_DEFAULT] = "Standaard (L3 + R3)",
    [UI_MENU_GROUP_SHORTCUTS] = "Sneltoetsen",
    [UI_MENU_PAD_GUIDE] = "Home / Guide",
    [UI_MENU_MENU_KEY] = "Toets instellingenmenu",
    [UI_MENU_MENU_KEY_DESC] = "Toets op het toetsenbord om het instellingenmenu te openen en sluiten. Delete schakelt dit uit.",
    [UI_MENU_MENU_ESC] = "Esc opent instellingenmenu",
    [UI_MENU_MENU_ESC_DESC] = "Uitgeschakeld opent Esc het menu niet en geeft het de cursor niet vrij tijdens het spelen. Esc sluit nog wel een geopend menu.",
    [UI_MENU_MENU_PAD] = "Controllerknop instellingenmenu",
    [UI_MENU_MENU_PAD_DESC] = "Controllerknop of combinatie om het instellingenmenu te openen en sluiten.",
    [UI_MENU_PERF_OVERLAY_KEY] = "Toets prestatie-overlay",
    [UI_MENU_PERF_OVERLAY_KEY_DESC] = "Toets om de prestatie-overlay te wisselen (Uit, FPS, Volledig). Delete schakelt dit uit.",
    [UI_MENU_PERF_OVERLAY_PAD_DESC] = "Standaard: beide stick-klikken schakelen de overlay. Uit: beide klikken gaan "
                                     "normaal naar het spel. F10 blijft beschikbaar.",
    [UI_MENU_PAD_LAYOUT] = "Knopindeling",
    [UI_MENU_PAD_LAYOUT_DESC] = "Welke knop A is. Nintendo: de rechter, zoals op een Switch. Xbox: de onderste, zoals "
                                "gelabeld op een Xbox-controller (kruis op een PlayStation-controller). Automatisch "
                                "kiest Nintendo voor controllers met Nintendo-labels en Xbox voor de rest. Welke "
                                "controller de aanwijzingen van het spel tonen, stel je in bij Knopsymbolen.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatisch",
    [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A rechts)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A onder)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "in gebruik: %s",
    [UI_MENU_PROMPTS] = "Knopsymbolen",
    [UI_MENU_PROMPTS_DESC] = "Van welke controller de aanwijzingen van het spel de knoppen tonen. Nintendo: die van "
                             "het spel zelf. Xbox: LB, RB, LT, RT, Menu, View en een richtingskruis, en A, B, X en Y "
                             "zoals gelabeld op de knop die de knopindeling hierboven indrukt (met Nintendo (A "
                             "rechts) heet de rechterknop B, dus de aanwijzingen voor A tonen B). PlayStation: de "
                             "symbolen op een PlayStation-controller (○ × △ □, L1, R1, L2, R2, Options en Share), op "
                             "de knop die de knopindeling hierboven indrukt. PC: de toetsen en muisknoppen van de "
                             "standaardindeling van het toetsenbord (E, Shift, Spatie, linkerklik...) en de muis voor "
                             "de camera. Het spel leest zijn aanwijzingen bij de start, dus ze veranderen na een "
                             "herstart. Ze horen bij de spelbestanden, dus een knop die je bij Besturing omzet, houdt "
                             "zijn oude aanwijzing op het scherm.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo",
    [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation",
    [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_AUTO] = "Automatisch",
    [UI_MENU_PROMPTS_LIVE] = "Live (het gebruikte apparaat)",
    [UI_MENU_PROMPTS_MISSING] = "symboolbestanden ontbreken: voer de installatie opnieuw uit",
    [UI_MENU_PROMPTS_FAILED] = "symboolbestanden beschadigd: voer de installatie opnieuw uit",
    [UI_MENU_PROMPTS_RESTART] = "symbolen veranderen na herstart",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "uit bij een spelresolutie die niet 16:9 is",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "geen indeling voor deze vorm: voer de installatie opnieuw uit",
    [UI_MENU_OUTPUT_RES_PREPARING] = "indeling wordt op de achtergrond gemaakt; gebruikt bij de volgende start",
    [UI_MENU_PROMPTS_PREPARING] = "symboolbestanden worden op de achtergrond gemaakt; gebruikt bij de volgende start",
    [UI_MENU_PREPARE_RETRY] = "Opnieuw proberen",
    [UI_MENU_PREPARE_RETRY_DESC] = "Start de hulpmiddelen van de installatie opnieuw om de ontbrekende "
                                   "interface-indeling of knopsymboolbestanden op de achtergrond te maken. Het spel "
                                   "blijft lopen; het gebruikt ze vanaf de volgende start.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "de hulpmiddelen van de installatie zijn niet gestart: voer de installatie "
                                     "opnieuw uit",
    [UI_MENU_PROMPTS_OFF_MODS] = "uit: een RomFS-mod vervangt hun bestanden",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "uit zolang TOTK_ROMFS_PATCHES is ingesteld",
    [UI_MENU_RESTART] = "Nu herstarten",
    [UI_MENU_RESTART_DESC] = "Sluit het spel en start het opnieuw met de nieuwe symbolen. Voortgang sinds je laatste "
                             "opslag gaat verloren.",
    [UI_MENU_RESTART_CONFIRM] = "Het spel nu herstarten? Voortgang sinds je laatste opslag gaat verloren.",
    [UI_MENU_RESTART_YES] = "Herstarten",
    [UI_MENU_RESTART_SAVING] = "Het spel slaat op: herstarten kan zo meteen.",
    [UI_MENU_GROUP_STICKS] = "Analoge sticks",
    [UI_MENU_LSTICK_DEADZONE] = "Dode zone linkerstick",
    [UI_MENU_RSTICK_DEADZONE] = "Dode zone rechterstick",
    [UI_MENU_STICK_DEADZONE_DESC] = "Hoe ver een stick moet bewegen voordat het spel het merkt. Verhoog hem als het "
                                    "personage of de camera vanzelf beweegt: laat de stick los, lees \"stick nu\" af "
                                    "en zet de dode zone een paar procent hoger.",
    [UI_MENU_STICK_DEADZONE_NOW] = "stick nu: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Muiscamera",
    [UI_MENU_MOUSE_MODE_DESC] = "Direct: de camera draait zover als de muis beweegt, zoals in een pc-game, zonder "
                                "dode zone of curve van de stick. Stickemulatie: de muis werkt als de rechterstick.",
    [UI_MENU_MOUSE_STICK] = "Stickemulatie",
    [UI_MENU_MOUSE_DIRECT] = "Direct",
    [UI_MENU_MENU_CURSOR] = "Muis in de spelmenu's",
    [UI_MENU_MENU_CURSOR_DESC] = "In de eigen menu's van het spel (titelscherm, inventaris, winkels, dialoogkeuzes) "
                                 "verschijnt de aanwijzer: het item eronder wordt geselecteerd, linkerklik bevestigt, "
                                 "rechterklik gaat terug. Alleen als de muis of een toets het laatst is gebruikt, "
                                 "zodat een controller de menu's ongewijzigd ziet (spel 1.4.3).",
    [UI_MENU_MAP_CLICK] = "Linkerklik op de kaart",
    [UI_MENU_MAP_CLICK_DESC] = "Op de kaart van de Purah Pad drukt de linkermuisknop A in bij de cursor van de kaart, "
                               "in plaats van de knop waaraan hij is gekoppeld (standaard Y). Vereist Muis in de "
                               "spelmenu's (spel 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Klikken in dialogen",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "Zolang een dialoogvenster open is, drukt linkerklik op B (de tekst gaat verder "
                                    "en het doorrollen wordt overgeslagen) en rechterklik op A, in plaats van de "
                                    "knoppen waaraan ze zijn gekoppeld (standaard Y, dat het dialooglogboek opent, en "
                                    "ZL). Dialoogkeuzes houden de aanwijzer: linkerklik kiest (spel 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Spelaanwijzer",
    [UI_MENU_POINTER_IMAGE_DESC] = "Zolang de cursor niet is vastgezet (de spelmenu's, dit menu, na Esc), toont het "
                                   "venster een eigen gouden pijlpunt in plaats van de systeempijl, op maat van de "
                                   "schaal van het scherm.",
    [UI_GAME_EXIT] = "Naar bureaublad",
    [UI_GAME_EXIT_CONFIRM] = "Afsluiten naar het bureaublad?\nVoortgang sinds de laatste keer opslaan gaat verloren.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Afsluiten naar het bureaublad?",
    [UI_GAME_EXIT_YES] = "Afsluiten",
    [UI_MENU_EXIT_BUTTONS] = "Naar bureaublad in de menu's van het spel",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Toont 'Naar bureaublad' op het tabblad Systeem van het pauzemenu (boven de terugkeer naar "
        "het titelscherm) en onderaan het titelmenu, waar een Switch 2 zonder upgradepakket Nintendo "
        "Switch 2 Edition toont. Vraagt het eerst en sluit het spel dan af zoals 'Spel afsluiten': "
        "voortgang sinds de laatste opslag gaat verloren. Alleen spelversie 1.4.3.",
    [UI_GAME_EXIT_CLOSING] = "Het spel wordt afgesloten...",
    [UI_MENU_QUICKSAVE] = "Snel opslaan en laden",
    [UI_MENU_QUICKSAVE_DESC] = "Eén toets slaat het spel meteen op en een andere laadt die opslag (de twee rijen "
                               "hieronder: standaard F6 en F7, zoals in Half-Life), zonder menu op het scherm. Alleen "
                               "toetsenbord- en muisknoppen, alleen spel 1.4.3. Snel opslaan vraagt het spel om een "
                               "van zijn eigen automatische opslagen, dus het vervangt de oudste automatische opslag "
                               "(de handmatige opslag blijft), bewaart er een kopie van als snelle opslag (de map "
                               "quicksave van het profiel) en toont \"Spel opgeslagen\" boven in het beeld. Snel "
                               "laden houdt het beeld op \"Snelle opslag wordt geladen\" terwijl het buiten zicht "
                               "door de laadlijst van het spel gaat, en het spel laadt de snelle opslag (ongeveer 5 "
                               "s). Waar het spel zelf geen automatische opslag zou maken (een tussenfilmpje, een "
                               "dialoog), wordt niets opgeslagen en meldt de regel dat.",
    [UI_MENU_QUICKSAVE_KEY] = "Toets snel opslaan",
    [UI_MENU_QUICKLOAD_KEY] = "Toets snel laden",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "De toets die snel opslaan of snel laden start; standaard F6 en F7, zoals in "
                                   "Half-Life. Kies de cel en druk op een toets of muisknop; Delete laat die zonder "
                                   "toets. Zolang snel opslaan aan staat, doen de twee toetsen niets anders (er "
                                   "verschijnt een melding als een toewijzing de toets ook gebruikt). totk.ini "
                                   "accepteert elke toetsnaam uit de toewijzingen (quicksave_key, quickload_key).",
    [UI_QS_SAVED] = "Spel opgeslagen",
    [UI_QS_LOADING] = "Snelle opslag wordt geladen",
    [UI_QS_NOT_NOW] = "Snel opslaan kan nu niet",
    [UI_QS_NONE] = "Er is nog geen snelle opslag (de toets voor snel opslaan maakt er een)",
    [UI_QS_FAILED] = "Snel opslaan mislukt: zie totk.log",
    [UI_QS_LOAD_FAILED] = "Snel laden mislukt: zie totk.log",
    [UI_MENU_MOUSE_SENS] = "Muisgevoeligheid camera",
    [UI_MENU_MOUSE_SENS_DESC] = "Hoe snel de muis de camera draait.",
    [UI_MENU_MOUSE_STRIP_VERTICAL] = "Verticale muis in snellijsten",
    [UI_MENU_MOUSE_STRIP_VERTICAL_DESC] = "Bij directe muisbesturing geeft verticale muisbeweging stappen omhoog en omlaag op de rechterstick in D-pad-snellijsten (voor 2D-mods zoals Material Columns). Per stap telt alleen de dominante as.",
    [UI_MENU_WALK_KEY] = "Looptoets",
    [UI_MENU_WALK_KEY_DESC] = "Houd hem ingedrukt om de sticks van het toetsenbord maar gedeeltelijk te kantelen, "
                              "zodat het toetsenbord loopt in plaats van rent. De loopschaal bepaalt hoeveel. "
                              "Controller en muis worden niet beïnvloed.",
    [UI_MENU_WALK_KEY_TAKEN] = "ook %s",
    [UI_MENU_TOGGLE_ZL] = "ZL in- en uitschakelen",
    [UI_MENU_TOGGLE_ZL_DESC] = "Druk één keer op de toets of muisknop voor ZL om ZL vast te houden en nogmaals om los te laten. De controller blijft hetzelfde werken.",
    [UI_MENU_WALK_SCALE] = "Loopschaal",
    [UI_MENU_WALK_SCALE_DESC] = "De kanteling van de toetsenbordsticks zolang de looptoets wordt ingedrukt. De helft "
                                "is lopen, volledig kantelen rennen.",
    [UI_MENU_FREECAM] = "Vrije camera",
    [UI_MENU_FREECAM_DESC] = "Laat een combinatie of een toets hieronder het beeld van Link losmaken en ermee "
                             "vliegen. Standaard uit: zolang het uit staat, draait de cameracode van het spel zoals "
                             "uitgebracht. Werkt na een herstart. Spelversies 1.1.0 en 1.4.3.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Zet Vrije camera hierboven aan en herstart",
    [UI_MENU_FREECAM_PAD] = "Combinatie vrije camera",
    [UI_MENU_FREECAM_PAD_DESC] = "Controllerknoppen die samen ingedrukt het beeld door drie fasen leiden: het verlaat "
                                 "Link en vliegt, het blijft staan waar het werd achtergelaten terwijl Link verder "
                                 "speelt, en het komt terug. Zolang het vliegt, krijgt het spel geen invoer: de "
                                 "linkerstick vliegt langs de kijkrichting en zijwaarts, de triggers omhoog en "
                                 "omlaag, de rechterstick draait, en elke druk op L of R halveert of verdubbelt de "
                                 "snelheid. Vastgezet loopt Link waar de linkerstick op het scherm heen wijst. "
                                 "Spelversies 1.1.0 en 1.4.3.",
    [UI_MENU_FREECAM_PAD_V143] = "Alleen spelversies 1.1.0 en 1.4.3",
    [UI_MENU_FREECAM_KEY] = "Toets vrije camera",
    [UI_MENU_FREECAM_KEY_DESC] = "Een toets die het beeld door dezelfde fasen leidt: het verlaat Link en vliegt, het "
                                 "blijft staan terwijl Link verder speelt, en het komt terug. Zolang het vliegt: W A "
                                 "S D vliegen langs de kijkrichting en zijwaarts, de toetsen gekoppeld aan ZR en ZL "
                                 "(standaard X en Z) omhoog en omlaag, de muis en de pijltoetsen draaien, en de "
                                 "toetsen gekoppeld aan L en R (Q en R) halveren of verdubbelen de snelheid. "
                                 "Spelversies 1.1.0 en 1.4.3.",
    [UI_MENU_GAME_V143_ONLY] = "Alleen spelversie 1.4.3",
    [UI_SAGE_TULIN] = "Tulin",
    [UI_SAGE_RIJU] = "Riju",
    [UI_SAGE_YUNOBO] = "Yunobo",
    [UI_SAGE_SIDON] = "Sidon",
    [UI_SAGE_TITLE] = "PACT DER WIJZEN",
    [UI_SAGE_SUBTITLE] = "VIER WIJZEN · VIER GELOFTEN",
    [UI_SAGE_CHOOSE] = "Kies een richting",
    [UI_SAGE_HINT] = "RICHTINGSKNOPPEN",
    [UI_SAGE_SELECTED] = "GEKOZEN",
    [UI_SAGE_NO_VOW] = "Gelofte ontbreekt",
    [UI_SAGE_LOCKED] = "Vergrendeld",
    [UI_SAGE_DISMISSED] = "Afwezig",
    [UI_SAGE_COOLDOWN] = "Laden",
    [UI_SAGE_UNAVAILABLE] = "Niet beschikbaar",
    [UI_SAGE_READY] = "Klaar",
    [UI_SAGE_SECONDS] = "%.0f s",
    [UI_SAGE_DPAD] = "Richtingsknoppen",
    [UI_SAGE_CAST] = "Gebruiken",
    [UI_SAGE_BACK] = "Terug",
    [UI_ACH_S_SAGE_WIND] = "Wijze van de wind",
    [UI_ACH_S_SAGE_LIGHTNING] = "Wijze van de bliksem",
    [UI_ACH_S_SAGE_FIRE] = "Wijze van het vuur",
    [UI_ACH_S_SAGE_WATER] = "Wijze van het water",
    [UI_MENU_SAGE_COVENANT] = "Wijzenwiel",
    [UI_MENU_SAGE_COVENANT_DESC] = "Houd L ingedrukt, kies het vak linksboven en laat L los. Gebruik de richtingsknoppen voor een kracht of druk op B om te annuleren. De minknop opent de kaart.",
    [UI_MENU_SAGE_PROMPT] = "Aanwijzingen bij wijzen",
    [UI_MENU_SAGE_PROMPT_LOCKED] = "Schakel het wijzenwiel in om interacties met A in de buurt uit te zetten.",
    [UI_MENU_SAGE_PROMPT_DESC] = "Toon de A-knop in de buurt van wijzen. Tijdens het zweven en op voertuigen blijven de aanwijzingen zichtbaar.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Spelaanpassingen",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Spelaanpassingen",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Muiswielbesturing voor draaien en afstand bij Ultrahand, wisselen van "
                                             "voorwerpen en wapens, en vloeiend zoomen op de kaart.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Ultrahand draaien met wiel",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Draai voorwerpen die Ultrahand vasthoudt direct met het muiswiel.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Ultrahand C-draaias",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "Houd C ingedrukt tijdens het scrollen om vastgehouden voorwerpen om "
                                               "de andere as te draaien.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Draaigevoeligheid Ultrahand",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "Hoe snel het muiswiel vastgehouden voorwerpen draait.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Ultrahand-afstand met wiel",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Rechterklik + muiswiel duwt vastgehouden voorwerpen weg of trekt ze "
                                                 "dichterbij.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Afstandsgevoeligheid Ultrahand",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "Hoe snel het muiswiel de afstand van voorwerpen verandert.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Wapenkeuze met wiel",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Scroll met het muiswiel tijdens vrij rondlopen om van wapen te wisselen. "
                                           "Bevestig met E.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Gevoeligheid wapenwiel",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Aantal scrollstappen om naar het volgende wapen te gaan.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Snelmenukeuze met wiel",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Scroll met het muiswiel door voorwerpen zolang een snelmenu open is.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Gevoeligheid snelmenuwiel",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Aantal scrollstappen om in snelmenu's naar het volgende voorwerp te "
                                               "gaan.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "A / D in snelmenu's",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Druk op A / D om in snelmenu's naar links en rechts te gaan.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Vloeiend kaartzoomen",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Vloeiend zoomen met naloop op de kaart van de Purah Pad met het muiswiel.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Gevoeligheid kaartzoom",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "Hoe snel het muiswiel op de kaart zoomt.",
    [UI_MENU_STICK_SENS] = "Camerasnelheid stick",
    [UI_MENU_STICK_SENS_DESC] = "Vermenigvuldigt de camerasnelheid van de rechterstick in het spel, topsnelheid "
                                "inbegrepen, bij elk van de vijf cameragevoeligheden van het spel. De muis houdt zijn "
                                "eigen instelling.",
    [UI_BINDS_HELP] = "Kies een cel en druk op A of Enter, daarna op de toets, muisknop of controllerknop. Delete of "
                      "X wist een cel. Een toets die al in gebruik is verhuist hierheen; een controllerknop ruilt met "
                      "de knop die hij vervangt.",
    [UI_BINDS_COL_KEY1] = "Toets 1",
    [UI_BINDS_COL_KEY2] = "Toets 2",
    [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Knoppen",
    [UI_BINDS_GROUP_MOVE] = "Beweging",
    [UI_BINDS_GROUP_CAMERA] = "Camera",
    [UI_BINDS_PRESS_KEY] = "Druk op een toets of muisknop voor %s",
    [UI_BINDS_PRESS_PAD] = "Druk op een controllerknop voor %s",
    [UI_BINDS_CANCEL_HINT] = "Esc annuleert, of wacht %d s",
    [UI_BINDS_TAKEN] = "%s is weggehaald bij %s",
    [UI_BINDS_SWAPPED] = "%s geruild met %s",
    [UI_BINDS_RESET] = "Alle knoppen herstellen",
    [UI_BINDS_RESET_DESC] = "Terug naar de standaardtoetsen en -controllerknoppen. De knopindeling hierboven geldt "
                            "weer: omgezette controllerknoppen blijven tot dit herstel waar je ze hebt gezet.",
    [UI_BIND_A] = "A",
    [UI_BIND_B] = "B",
    [UI_BIND_X] = "X",
    [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Linkerstick indrukken",
    [UI_BIND_RCLICK] = "Rechterstick indrukken",
    [UI_BIND_L] = "L",
    [UI_BIND_R] = "R",
    [UI_BIND_ZL] = "ZL",
    [UI_BIND_ZR] = "ZR",
    [UI_BIND_PLUS] = "Plus",
    [UI_BIND_MINUS] = "Min",
    [UI_BIND_LEFT] = "Richtingskruis links",
    [UI_BIND_UP] = "Richtingskruis omhoog",
    [UI_BIND_RIGHT] = "Richtingskruis rechts",
    [UI_BIND_DOWN] = "Richtingskruis omlaag",
    [UI_BIND_LSTICK_LEFT] = "Naar links",
    [UI_BIND_LSTICK_UP] = "Vooruit",
    [UI_BIND_LSTICK_RIGHT] = "Naar rechts",
    [UI_BIND_LSTICK_DOWN] = "Achteruit",
    [UI_BIND_RSTICK_LEFT] = "Camera links",
    [UI_BIND_RSTICK_UP] = "Camera omhoog",
    [UI_BIND_RSTICK_RIGHT] = "Camera rechts",
    [UI_BIND_RSTICK_DOWN] = "Camera omlaag",
    [UI_BIND_DESC_A] = "Gebruiken, oppakken, praten.",
    [UI_BIND_DESC_B] = "Rennen, annuleren, terug.",
    [UI_BIND_DESC_X] = "Springen.",
    [UI_BIND_DESC_Y] = "Aanvallen.",
    [UI_BIND_DESC_LCLICK] = "Hurken.",
    [UI_BIND_DESC_RCLICK] = "Eerstepersoonsweergave.",
    [UI_BIND_DESC_L] = "Vaardigheden.",
    [UI_BIND_DESC_R] = "Wapen gooien.",
    [UI_BIND_DESC_ZL] = "Schild, vastzetten.",
    [UI_BIND_DESC_ZR] = "Boog.",
    [UI_BIND_DESC_PLUS] = "Menu, inventaris.",
    [UI_BIND_DESC_MINUS] = "Kaart.",
    [UI_BIND_DESC_DPAD] = "Snelkeuze.",
    [UI_BIND_DESC_MOVE] = "Beweegt Link zoals de linkerstick. De linkerstick van de controller werkt ook altijd.",
    [UI_BIND_DESC_CAMERA] = "Draait de camera zoals de rechterstick. De muis en de rechterstick van de controller "
                            "werken ook altijd.",
    [UI_BIND_SHAKE] = "Camerastick schudden",
    [UI_BIND_DESC_SHAKE] = "Zwaait de rechterstick voor het spel naar links en rechts: maakt een vastgemaakt "
                           "onderdeel los van wat Ultrahand vasthoudt. Ingedrukt houden blijft schudden.",
    [UI_KEY_SPACE] = "Spatie",
    [UI_KEY_TAB] = "Tab",
    [UI_KEY_LSHIFT] = "Linker Shift",
    [UI_KEY_LCTRL] = "Linker Ctrl",
    [UI_KEY_UP] = "Pijl omhoog",
    [UI_KEY_DOWN] = "Pijl omlaag",
    [UI_KEY_LEFT] = "Pijl links",
    [UI_KEY_RIGHT] = "Pijl rechts",
    [UI_KEY_MOUSE_L] = "Linkermuisknop",
    [UI_KEY_MOUSE_R] = "Rechtermuisknop",
    [UI_KEY_MOUSE_M] = "Middelste muisknop",
    [UI_KEY_MOUSE_X1] = "Muis 4",
    [UI_KEY_MOUSE_X2] = "Muis 5",
    [UI_KEY_ENTER] = "Enter",
    [UI_KEY_BACKSPACE] = "Backspace",
    [UI_KEY_RSHIFT] = "Rechter Shift",
    [UI_KEY_RCTRL] = "Rechter Ctrl",
    [UI_KEY_LALT] = "Alt",
    [UI_KEY_CAPSLOCK] = "Caps Lock",
    [UI_KEY_INSERT] = "Insert",
    [UI_KEY_DELETE] = "Delete",
    [UI_KEY_HOME] = "Home",
    [UI_KEY_END] = "End",
    [UI_KEY_PAGEUP] = "Page Up",
    [UI_KEY_PAGEDOWN] = "Page Down",
    [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Onderste knop",
    [UI_PAD_EAST] = "Rechterknop",
    [UI_PAD_WEST] = "Linkerknop",
    [UI_PAD_NORTH] = "Bovenste knop",
    [UI_PAD_LSTICK] = "Linkerstick",
    [UI_PAD_RSTICK] = "Rechterstick",
    [UI_PAD_L] = "Linker schouderknop",
    [UI_PAD_R] = "Rechter schouderknop",
    [UI_PAD_START] = "Start",
    [UI_PAD_BACK] = "Terug",
    [UI_PAD_DPAD_LEFT] = "Richtingskruis links",
    [UI_PAD_DPAD_UP] = "Richtingskruis omhoog",
    [UI_PAD_DPAD_RIGHT] = "Richtingskruis rechts",
    [UI_PAD_DPAD_DOWN] = "Richtingskruis omlaag",
    [UI_PAD_ZL] = "Linkertrigger",
    [UI_PAD_ZR] = "Rechtertrigger",
    [UI_PAD_LPADDLE1] = "Linker achterknop",
    [UI_PAD_RPADDLE1] = "Rechter achterknop",
    [UI_PAD_LPADDLE2] = "Linker achterknop 2",
    [UI_PAD_RPADDLE2] = "Rechter achterknop 2",
    [UI_PAD_TOUCHPAD] = "Touchpadklik",
    [UI_PAD_CROSS] = "Kruis",
    [UI_PAD_CIRCLE] = "Cirkel",
    [UI_PAD_SQUARE] = "Vierkant",
    [UI_PAD_TRIANGLE] = "Driehoek",
    [UI_MENU_AMIIBO_DIR] = "Amiibomap",
    [UI_MENU_AMIIBO_OPEN] = "Openen",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Standaardmap",
    [UI_MENU_AMIIBO_REFRESH] = "Vernieuwen",
    [UI_MENU_AMIIBO_PICK] = "Amiibo-dumps (.bin- of .nfc-bestanden van 540 bytes):",
    [UI_MENU_AMIIBO_NO_DIR] = "Kan de map %s niet openen",
    [UI_MENU_AMIIBO_READER] = "NFC-lezer",
    [UI_MENU_AMIIBO_STATE] = "Lezer:",
    [UI_MENU_AMIIBO_STATE_IDLE] = "gereed",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "het spel wacht op een amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "amiibo op de lezer",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "het spel leest de amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "uit",
    [UI_MENU_AMIIBO_FILE] = "Gekozen bestand:",
    [UI_MENU_AMIIBO_NO_FILE] = "(geen bestand gekozen)",
    [UI_MENU_AMIIBO_TAP] = "Amiibo aanhouden",
    [UI_MENU_AMIIBO_REMOVE] = "Amiibo weghalen",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Amiibo na het aanhouden vanzelf weghalen",
    [UI_MENU_AMIIBO_HOLD] = "Tijd op de lezer",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo op de lezer:",
    [UI_MENU_AMIIBO_NO_TAG] = "Geen amiibo op de lezer.",
    [UI_MENU_AMIIBO_TAG_FILE] = "Bestand: %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Personage %s, serie %02x, nummer %04x, type %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID: %s",
    [UI_MENU_AMIIBO_READY] = "Gereed",
    [UI_MENU_AMIIBO_TAPPED] = "Aangehouden: %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "Geen amiibo-dump (NTAG215 van 540 bytes): %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo weggehaald",
    [UI_MENU_AMIIBO_STATUS] = "Status: %s",
    [UI_MENU_MENU_LANG] = "Menutaal",
    [UI_MENU_MENU_LANG_DESC] = "Taal van dit menu en de prestatieweergave.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatisch (uit Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Toont \"Speelt TotK Recomp\" met de speeltijd in je Discord-status terwijl het spel "
                                 "draait. discord_app_id en discord_image in totk.ini kiezen de applicatie.",
    [UI_MENU_GROUP_COMPANION] = "Bijbehorende apps", [UI_MENU_CONTROL] = "Verbinding voor kaartapps",
    [UI_MENU_CONTROL_DESC] = "Laat een kaart of een andere app op deze pc Link volgen: die kan lezen waar hij is en welke kant "
                             "hij op kijkt. Alleen programma's op deze pc kunnen verbinding maken, en ze kunnen niets in het "
                             "spel veranderen. Andere poort: control in totk.ini.",
    [UI_MENU_CONTROL_ON] = "Aan, poort %s", [UI_MENU_CONTROL_LISTENING] = "luistert",
    [UI_MENU_CONTROL_BUSY] = "poort in gebruik",
    [UI_MENU_ADV_WARNING] = "Deze instellingen zijn voor testen en probleemoplossing. Wijzig ze alleen als je weet "
                            "waarom.",
    [UI_MENU_GROUP_SCHED] = "Planning",
    [UI_MENU_GROUP_SHADERS] = "Shaders en pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Texturen en geheugen",
    [UI_MENU_GROUP_FIXES] = "Rendercorrecties",
    [UI_MENU_GROUP_VULKAN] = "Vulkan",
    [UI_MENU_GROUP_DIAG] = "Diagnose",
    [UI_MENU_ASYNC_PREEMPT] = "Onderbreking op virtuele kernen",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Laat een spelthread een andere op dezelfde virtuele kern onderbreken.",
    [UI_MENU_PREEMPT_OFF] = "Uit",
    [UI_MENU_PREEMPT_ON] = "Aan",
    [UI_MENU_PREEMPT_INHERIT] = "Alleen overerving",
    [UI_MENU_REPLAY_ASYNC] = "GPU-beeldvoorbereiding op eigen thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Bereidt beelden voor de GPU voor op een aparte thread in plaats van de spelthread. "
                                  "Voegt tot één beeld vertraging toe.",
    [UI_MENU_REPLAY_WORKERS] = "Threads GPU-beeldvoorbereiding",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Stelt grote beelden voor de GPU samen op meerdere threads tegelijk. Helpt als de "
                                    "CPU de beeldsnelheid beperkt; vereist 8 of meer logische processors. Uit stelt "
                                    "ze samen op één thread.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "nu: %s",
    [UI_MENU_TIMER_1MS] = "Windows-timer van 1 ms",
    [UI_MENU_TIMER_1MS_DESC] = "Verhoogt de resolutie van de systeemtimer naar 1 ms voor een gelijkmatiger beeldritme.",
    [UI_MENU_SYNC_AHEAD] = "Eén beeld voor op de GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "Het spel bouwt het volgende beeld terwijl de videokaart het vorige nog tekent. Meer beelden per seconde, één beeld meer invoervertraging.",
    [UI_MENU_HOST_CHECKPOINT] = "Snelle kernoverdracht",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "Een spelthread geeft zijn virtuele kern aan een belangrijkere thread zodra hij de code van de port verlaat, niet pas bij zijn volgende systeemaanroep.",
    [UI_MENU_PIPE_WAIT] = "Afhandeling van wachtende draws",
    [UI_MENU_PIPE_WAIT_DESC] = "Standaard houdt de huidige planning met een gereserveerde worker voor wachtende "
                               "draws; Oud (draw) gebruikt de vorige planning.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Standaard",
    [UI_MENU_PIPE_WAIT_DRAW] = "Oud (draw)",
    [UI_MENU_PIPE_SKIP] = "Overgeslagen draws tijdens pipelinebouw",
    [UI_MENU_PIPE_SKIP_DESC] = "Welke draws worden weggelaten in plaats van op hun pipeline te wachten.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Strikt",
    [UI_MENU_PIPE_SKIP_ANY] = "Alle",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Volledigschermpassen",
    [UI_MENU_LIB_PREBUILD] = "Stagebibliotheken vooraf bouwen",
    [UI_MENU_LIB_PREBUILD_DESC] = "Bouwt shader-stagebibliotheken vooraf op de achtergrond.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Threads voor stagebibliotheken",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Threads voor het vooraf bouwen; Automatisch kiest een aantal op basis van "
                                          "je CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Pipelines vooraf bouwen",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Bouwt bekende pipelines vooraf.",
    [UI_MENU_PREWARM_XLATE] = "Vertaler voorverwarmen",
    [UI_MENU_PREWARM_XLATE_DESC] = "Threads die bekende shaders bij de start vertalen; Automatisch neemt de helft van "
                                   "de CPU-threads, maximaal 16.",
    [UI_MENU_GPL] = "Graphics-pipelinebibliotheek",
    [UI_MENU_GPL_DESC] = "Gebruikt de Vulkan-extensie voor pipelinebibliotheken; zet hem uit als je stuurprogramma er "
                         "problemen mee heeft.",
    [UI_MENU_ASTC] = "ASTC-textuurdecodering",
    [UI_MENU_ASTC_DESC] = "Waar gecomprimeerde ASTC-texturen worden gedecodeerd.",
    [UI_MENU_ASTC_AUTO] = "Automatisch",
    [UI_MENU_ASTC_GPU] = "GPU-shader",
    [UI_MENU_ASTC_NATIVE] = "Native",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "GPU-geheugenmodus",
    [UI_MENU_MEMORY_DESC] = "Hoe het spelgeheugen met de GPU wordt gedeeld.",
    [UI_MENU_MEMORY_AUTO] = "Automatisch",
    [UI_MENU_MEMORY_IMPORT] = "Importeren",
    [UI_MENU_MEMORY_MIRROR] = "Spiegelen",
    [UI_MENU_MEMORY_VERIFY] = "Controleren",
    [UI_MENU_TEX_ALIAS] = "Textuur-aliasing",
    [UI_MENU_TEX_ALIAS_DESC] = "Een nieuwe textuur in het geheugen van een levende textuur begint met die inhoud in "
                               "plaats van leeg.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Limiet textuurgeheugen",
    [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Percentage videogeheugen waarboven texturen die het spel heeft vrijgegeven "
                                       "worden weggegooid (ze komen terug uit de opslag als ze weer nodig zijn). 0 "
                                       "bewaart ze.",
    [UI_MENU_ASTC_BC] = "ASTC comprimeren naar BC3",
    [UI_MENU_ASTC_BC_DESC] = "Met de GPU-decoder: codeert gedecodeerde ASTC-texturen opnieuw naar BC3, een kwart van "
                             "het videogeheugen. Voor GPU's met 4 GB of minder; texturen ogen iets blokkeriger.",
    [UI_MENU_LOD_GUARD] = "LOD-bewaking",
    [UI_MENU_LOD_GUARD_DESC] = "Voorkomt dat voorwerpen een beeld lang op de verkeerde plek oplichten of de verte "
                               "plat oogt, door te wachten tot het spel klaar is met het herschrijven van de "
                               "detailniveaugegevens voordat de GPU ze leest.",
    [UI_MENU_FIX_C0] = "Correctie constantenbuffer",
    [UI_MENU_FIX_C0_DESC] = "Vult de door het stuurprogramma gereserveerde constantenbank c0 (opslaggroottes, "
                            "dispatchgrootte, puntgrootte, basisinstantie) in plaats van nullen te lezen.",
    [UI_MENU_FIX_ZERO] = "Nieuw GPU-geheugen op nul zetten",
    [UI_MENU_FIX_ZERO_DESC] = "Nieuwe GPU-geheugenpools beginnen gevuld met nullen, zoals Switch-geheugen.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Deeltjes na DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "Met DLAA worden stof en andere deeltjes over het beeld getekend dat DLSS al "
                                        "heeft gladgestreken, zoals het spel ze zonder DLSS tekent: kleine deeltjes "
                                        "in mist (heiligdommen) verdwijnen niet meer en laten geen sporen meer "
                                        "achter. Mist en wolken gaan nog steeds door DLSS, zodat verre randen tegen "
                                        "de lucht schoon blijven. Uit: DLSS verwerkt ook de deeltjes, zoals voorheen. "
                                        "Alleen in DLAA-modus; de upscalingmodi van DLSS verwerken ze altijd. Werkt "
                                        "meteen.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Vaste DLSS-belichting",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS neemt de helderheid van het spelbeeld zoals ze is, in plaats van de "
                                         "belichting per beeld te schatten: in donkere scènes (de Diepten) worden "
                                         "grote mistige vlakken niet meer een beeld lang donkerder of lichter terwijl "
                                         "de camera beweegt. Uit: DLSS schat de belichting zelf, zoals voorheen. "
                                         "Werkt meteen.",
    [UI_MENU_BIND_SKIP] = "Herhaalde bindingen overslaan",
    [UI_MENU_BIND_SKIP_DESC] = "Optimalisatie: slaat ongewijzigde bindingen over.",
    [UI_MENU_SHADER_MEMO] = "Shadergeheugen",
    [UI_MENU_SHADER_MEMO_DESC] = "Optimalisatie: onthoudt shaderopzoekingen.",
    [UI_MENU_PIPE_MEMO] = "Pipelinegeheugen",
    [UI_MENU_PIPE_MEMO_DESC] = "Optimalisatie: hergebruikt de pipeline van de vorige draw als de toestand zich "
                               "herhaalt.",
    [UI_MENU_TEX_MEMO] = "Geheugen textuurbindingen",
    [UI_MENU_TEX_MEMO_DESC] = "Optimalisatie: onthoudt textuurdescriptors tussen draws.",
    [UI_MENU_DESC_TEMPLATE] = "Descriptorsjablonen",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Optimalisatie: werkt descriptors in bulk bij.",
    [UI_MENU_PUSH_SKIP] = "Herhaalde push constants overslaan",
    [UI_MENU_PUSH_SKIP_DESC] = "Optimalisatie: slaat ongewijzigde push constants over.",
    [UI_MENU_SPLIT_DRAWS] = "Vroege GPU-indiening",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Dient GPU-werk tussen passen in delen in, elke N draws, zodat de GPU eerder begint; "
                                 "0 zet het uit.",
    [UI_MENU_VK_VALIDATION] = "Validatielaag",
    [UI_MENU_VK_VALIDATION_DESC] = "Controleert elke Vulkan-aanroep en vertraagt het spel sterk.",
    [UI_MENU_VK_VALIDATION_MISSING] = "De validatielaag is niet geïnstalleerd.",
    [UI_MENU_VK_DYN_VERTEX] = "Dynamische vertextoestand",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Dwingt dynamische vertexinvoer aan of uit; de standaard hangt af van de GPU.",
    [UI_MENU_VK_DYN_A2C] = "Dynamische alpha-to-coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Dwingt dynamische alpha-to-coverage aan of uit. Standaard: uit bij het "
                                "AMD-stuurprogramma voor RDNA 2 en ouder, dat personages er zwart mee tekent, elders "
                                "aan.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Subgroepgrootte vastzetten",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Zet de subgroepgrootte van de shaders vast.",
    [UI_MENU_TRACE] = "Prestatielogboek",
    [UI_MENU_TRACE_DESC] = "Schrijft beeldtijden naar een bestand.",
    [UI_MENU_FLIGHT] = "Zwarte doos",
    [UI_MENU_FLIGHT_DESC] = "Houdt een korte geschiedenis bij en slaat die op als een beeld vastloopt.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Drempel voor vastlopers (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Beeldtijd die als vastloper telt.",
    [UI_MENU_PASS_CRUMBS] = "GPU-pasmarkeringen",
    [UI_MENU_PASS_CRUMBS_DESC] = "Na een GPU-crash noemt het logboek de renderpas die bezig was. Automatisch: alleen "
                                 "AMD. Aan: ook NVIDIA, wat iets prestaties kost.",
    [UI_MENU_INPUT_RECORD] = "Invoer opnemen",
    [UI_MENU_INPUT_RECORD_DESC] = "Schrijft je invoer naar een bestand voor foutrapporten.",
    [UI_MENU_OPEN_LOG] = "Logmap openen",
    [UI_MENU_OPEN_LOG_DESC] = "Toont de map met de logbestanden.",
    [UI_MENU_COPY_INFO] = "Systeeminfo kopiëren",
    [UI_MENU_COPY_INFO_DESC] = "Kopieert GPU, stuurprogramma, CPU, RAM en gewijzigde instellingen naar het klembord.",
    [UI_MENU_COPY_INFO_DONE] = "Gekopieerd",
    [UI_MENU_ACTION_FAILED] = "werkte niet",
    [UI_MENU_RESET] = "Alle instellingen herstellen",
    [UI_MENU_RESET_DESC] = "Geldt voor alle tabbladen.",
    [UI_MENU_RESET_CONFIRM] = "Alle instellingen terugzetten naar standaard?",
    [UI_MENU_RESET_YES] = "Herstellen",
    [UI_MENU_RESET_NO] = "Annuleren",
    [UI_MENU_OV_FPS] = "%.0f FPS",
    [UI_MENU_OV_FRAME_MS] = "%.1f ms",
    [UI_MENU_OV_GAME_PCT] = "spel %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "FPS",
    [UI_MENU_OV_FRAME_LABEL] = "Beeld",
    [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% laagst %.0f",
    [UI_MENU_OV_LOW01] = "0,1%% laagst %.0f",
    [UI_MENU_OV_GPU] = "GPU",
    [UI_MENU_OV_CPU] = "CPU",
    [UI_MENU_OV_RAM] = "RAM",
    [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperatuur",
    [UI_MENU_OV_POWER] = "Vermogen",
    [UI_MENU_OV_CLOCK] = "Kloksnelheid",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "GPU-beeldvoorbereiding",
    [UI_MENU_OV_GPU_TIME] = "GPU bezig per beeld",
    [UI_MENU_OV_PIPE_WAIT] = "Pipelinewachttijden",
    [UI_MENU_OV_SHADER_WAIT] = "Shaderwachttijden",
    [UI_MENU_OV_TEX_UPLOADS] = "Textuuruploads",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%",
    [UI_MENU_OV_FMT_TEMP] = "%.0f °C",
    [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz",
    [UI_MENU_OV_FMT_GB] = "%.1f GB",
    [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "spel %.1f GB",
    [UI_MENU_OV_FMT_MS] = "%.2f ms",
    [UI_MENU_OV_PER_FRAME] = "%.1f per beeld",
    [UI_MENU_OV_WINDOW] = "Venster",
    [UI_MENU_OV_OUTPUT] = "Spelbeeld",
    [UI_MENU_OV_SCENE] = "3D-scène",
    [UI_MENU_OV_UPSCALER] = "3D-upscaler",
    [UI_MENU_OV_SCALING] = "Schaling",
    [UI_MENU_OV_LIMIT] = "Beeldlimiet",
    [UI_MENU_OV_PRESENT] = "Weergave",
    [UI_MENU_OV_SHOWN] = "Getoond",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, scherpte %d%%",
    [UI_MENU_OV_SCALE_NONE] = "geen (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilineair",
    [UI_MENU_OV_SCALE_DOWN] = "bilineair (FSR vergroot alleen)",
    [UI_MENU_TAB_CHEATS] = "Cheats",
    [UI_MENU_CHEATS_NONE] = "Geen cheats voor deze spelversie. De cheats van een mod zijn een Atmosphère-cheatbestand "
                            "in zijn cheats-map, genoemd naar de build van het spel: mods\\<mod>\\cheats\\%s. Start "
                            "het spel opnieuw om ze te lezen. Voor cheats die de spelcode wijzigen, bouwt het spel "
                            "zichzelf bij de start opnieuw (enkele minuten).",
    [UI_MENU_CHEATS_MOD] = "%s: %d cheats",
    [UI_MENU_CHEAT_CODE_DESC] = "Wijzigt de spelcode. Schakelt meteen.",
    [UI_MENU_CHEAT_KEY_DESC] = "Wijzigt de spelcode zolang je %s ingedrukt houdt. Schakelt meteen.",
    [UI_MENU_CHEAT_DATA_DESC] = "Schrijft elk beeld naar het spelgeheugen zolang hij aan staat.",
    [UI_MENU_CHEAT_MASTER] = "altijd aan",
    [UI_MENU_CHEAT_MASTER_DESC] = "De mastercode van het bestand: hij staat altijd aan.",
    [UI_MENU_CHEAT_RESTORE] = "niet nodig",
    [UI_MENU_CHEAT_RESTORE_DESC] = "Hij schrijft alleen de oorspronkelijke spelcode terug. Een cheat uitzetten doet "
                                   "dat al.",
    [UI_MENU_CHEAT_REBUILD] = "na de herbouw",
    [UI_MENU_CHEAT_REBUILD_DESC] = "Deze cheat wijzigt de spelcode en is nieuw of bewerkt sinds het spel werd "
                                   "gebouwd. Het spel bouwt hem in bij de volgende start (enkele minuten), of gebruik "
                                   "Spel nu herbouwen.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "niet ondersteund",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "Deze cheat kan niet worden gebruikt met deze spelversie:",
    [UI_MENU_CHEATS_REBUILD] = "Spel nu herbouwen",
    [UI_MENU_CHEATS_REBUILD_DESC] = "Sommige cheats wijzigen de spelcode en zijn niet ingebouwd: ze zijn nieuw of "
                                    "bewerkt, of hun laatste herbouw is mislukt of geannuleerd. Sluit het spel; de "
                                    "installatie bouwt ze in (enkele minuten) en start het spel opnieuw. Voortgang "
                                    "sinds je laatste opslag gaat verloren.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "Deze mod past de spelcode aan (exefs) op een manier die de port niet kan "
                                       "toepassen, dus de hele mod blijft uit. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Zijn codepatches (exefs) zijn gemaakt voor een andere spelversie.",
    [UI_MENU_MODS_EXEFS_ON] = "Codepatches in gebruik: %d bestanden.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Codepatches in gebruik: %d bestanden. Ze vervangen de eigen patch %s van de "
                                      "port, die uit blijft zolang deze mod aan staat.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Zijn eigen spelcode (%s) wordt niet geladen: de rest van de mod wordt gebruikt. "
                                  "Zet de mod uit als het spel zich ermee misdraagt.",
    [UI_MENU_MODS_PLUGIN_ON] = "Zijn plug-in draait: %d hooks in de spelcode.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Zijn plug-in %s kan niet draaien in de port: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "De hele mod blijft uit. Zijn schakelaar \"... gebruiken zonder zijn code\" "
                                      "hieronder gebruikt de rest ervan.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Zijn plug-in blijft deze keer uit: hij startte anders dan bij het bouwen (%s). Het "
                                "spel bouwt hem opnieuw bij de volgende start.",
    [UI_MENU_MODS_WITHOUT_CODE] = "%s gebruiken zonder zijn code",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "De mod hierboven brengt code mee die de port niet kan uitvoeren: eigen "
                                       "spelcode (een subsdk-plug-in of een vervangen main) of codepatches (exefs) "
                                       "die de port niet kan toepassen. Uit: de hele mod blijft uit. Aan: die code "
                                       "wordt weggelaten en de rest van de mod wordt gebruikt: zijn RomFS-bestanden, "
                                       "cheats en de codepatches die werken. Zijn bestanden kunnen de ontbrekende "
                                       "code verwachten; zet het weer uit als het spel zich misdraagt. Werkt bij de "
                                       "volgende start.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "Aan voor elke mod: mods_without_code = 1 in totk.ini.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u van zijn codepatchbestanden (exefs) kunnen niet worden toegepast en worden "
                                   "weggelaten: de rest van de mod wordt gebruikt. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u van zijn bestanden vervangen die van %s, dat lager in de lijst staat.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u bytes van zijn wijzigingen in de spelgegevens komen van %s, dat hoger in de "
                                     "lijst staat.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u bytes van zijn wijzigingen in de spelgegevens vervangen die van %s, dat lager "
                                    "in de lijst staat.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u van zijn codepatchplaatsen worden overschreven door %s, dat hoger in de "
                                     "lijst staat.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "Hij overschrijft %u codepatchplaatsen van %s, dat lager in de lijst staat.",
    // The loading window (loadwin_win.c)
    [UI_LW_STAGE_START] = "Voorbereiden",
    [UI_LW_STAGE_GPU] = "Graphics starten",
    [UI_LW_STAGE_FILES] = "Spelbestanden voorbereiden",
    [UI_LW_STAGE_SHADERS] = "Shaders laden",
    [UI_LW_STAGE_PIPELINES] = "Pipelines bouwen",
    [UI_LW_STAGE_GAME] = "Spel starten",
    [UI_LW_FAILED] = "Het spel is gestopt",
    [UI_LW_FAILED_HINT] = "Het logboek hieronder zegt waarom. Kopieer het voor een foutmelding en sluit dan dit venster.",
    [UI_LW_VERSION] = "v%s · spel %s",
    [UI_LW_COUNT] = "%s van %s",
    [UI_LW_LEFT_ITEMS] = "nog %s",
    [UI_LW_LEFT_SEC] = "nog ongeveer %d s",
    [UI_LW_LEFT_MIN] = "nog ongeveer %d min",
    [UI_LW_LEFT_FEW] = "nog een paar seconden",
    [UI_LW_ALSO] = "Ook: %s",
    [UI_LW_GAME_SEC] = "Het spel start over ongeveer %d s",
    [UI_LW_GAME_MIN] = "Het spel start over ongeveer %d min",
    [UI_LW_GAME_SOON] = "Het spel start zo",
    [UI_LW_ELAPSED] = "Verstreken %d:%02d",
    [UI_LW_DETAILS] = "Details",
    [UI_LW_HIDE] = "Details verbergen",
    [UI_LW_COPY] = "Logboek kopiëren",
    [UI_LW_COPIED] = "Gekopieerd",
    [UI_LW_CLOSE] = "Sluiten en spel afsluiten",
    [UI_LW_THOUSANDS] = ".",
    [UI_MENU_GROUP_WINDOW] = "Venster en scherm",
    [UI_MENU_GROUP_FRAMERATE] = "Framerate",
    [UI_MENU_GROUP_CAMERA] = "Camera",
    [UI_MENU_GROUP_WORLD] = "Wereldkwaliteit en schaduwen",
    [UI_MENU_MONITOR_HINT] = "Je scherm: %d × %d",
    [UI_MENU_REFRESH_HINT] = "Je scherm draait op %.0f Hz. Limieten die daar precies op delen zijn het vloeiendst (of elke limiet met FreeSync / G-Sync).",
    [UI_MENU_RENDER_SIZE_HINT] = "Huidige 3D-rendergrootte: %u × %u.",
    [UI_MENU_GROUP_SYSTEM] = "Taal en systeem",
    [UI_MENU_GROUP_PORT_FEATURES] = "Port-functies",
    [UI_MENU_GROUP_PROFILES_UPDATES] = "Profielen en updates",
    [UI_MENU_GROUP_GAMEPAD] = "Controller",
    [UI_MENU_GROUP_KBM] = "Toetsenbord en muis",
    [UI_MENU_GROUP_HIGHFPS] = "Fixes voor hoge FPS",
    [UI_MENU_SEARCH_HINT] = "Zoek instellingen, mods, cheats...",
    [UI_MENU_SEARCH_ALL] = "Alles",
    [UI_MENU_SEARCH_TAB] = "Sectie",
    [UI_MENU_SEARCH_NONE] = "Geen overeenkomende instellingen gevonden.",
    [UI_MENU_SEARCH_AMIIBO_JUMP] = "Open Amiibo-sectie",
    [UI_MENU_RESET_TAB] = "Sectie resetten",
    [UI_MENU_RESET_TAB_CONFIRM] = "Alle instellingen in deze sectie terugzetten naar standaardwaarden?",
    [UI_CONFIG_PLAY] = "Spelen",
    [UI_CONFIG_CLOSE] = "Sluiten",
    [UI_CONFIG_RETRY] = "Opnieuw",
    [UI_CONFIG_DISCARD] = "Wijzigingen negeren",
    [UI_MENU_MODS_TKMM_TIP] = "Tip: gebruik TKMM om conflicterende RomFS-mods samen te voegen.",
    [UI_MENU_MODS_TKMM_CONFLICT] = "RomFS-conflicten gevonden (%d paren). De bovenste mod wint. Gebruik TKMM om ze netjes samen te voegen.",
    [UI_MENU_MODS_ADD_ZIP] = "+ Uit .zip",
    [UI_MENU_MODS_ADD_FOLDER] = "+ Map",
    [UI_MENU_MODS_REFRESH] = "Vernieuwen",
    [UI_MENU_MODS_DELETE] = "Verwijderen",
    [UI_MENU_MODS_DELETE_CONFIRM] = "Mod \"%s\" verwijderen uit de mods-map?",
    [UI_MENU_MODS_OVERWRITE_CONFIRM] = "Bestaande modmap(pen) vervangen: %s?",
    [UI_MENU_MODS_INSTALLING] = "Mod installeren...",
    [UI_MENU_MODS_INSTALL_OK] = "%d mod(s) geïnstalleerd.",
    [UI_MENU_MODS_INSTALL_RESTART] = "%d mod(s) geïnstalleerd. Herstart om toe te passen.",
    [UI_MENU_MODS_ERR_ARCHIVE] = "Niet-ondersteund archiefformaat. Pak uit of herpak als .zip.",
    [UI_MENU_MODS_ERR_TKMM] = "Dit lijkt een TKMM/BCML-pakket. Voeg het eerst samen in TKMM.",
    [UI_MENU_MODS_ERR_EMPTY] = "Geen modmappen (romfs, exefs of cheats) gevonden.",
    [UI_MENU_MODS_ERR_UNSAFE] = "Archief bevat onveilige paden of overschrijdt limieten.",
    [UI_MENU_MODS_ERR_FAILED] = "Mod installeren mislukt.",
    [UI_MENU_MODS_MOVE_LOCKED] = "Volgorde wijzigen is uitgeschakeld tijdens het zoeken.",
    [UI_MENU_SEARCH_TITLE] = "Zoeken",
    [UI_MENU_OSK_SPACE] = "Spatie",
    [UI_MENU_OSK_DELETE] = "Wissen",
    [UI_MENU_OSK_CLEAR] = "Leeg",
    [UI_MENU_OSK_CANCEL] = "Annuleren",
    [UI_MENU_OSK_OK] = "OK",
    [UI_MENU_OSK_HINT] = "%s: typen   %s: wissen   %s: OK",
    [UI_MENU_PAD_HINT] = "%s/%s: Sectie   %s: Zoeken   %s: Alles/Sectie",
    [UI_MENU_CHEATS_ADD_TXT] = "+ .txt laden",
    [UI_MENU_CHEATS_INSTALL_OK] = "Cheat toegevoegd aan mods/%s. Start opnieuw om toe te passen.",
    [UI_MENU_MODS_ADD] = "+ Mod toevoegen",
    [UI_MENU_MODS_GAMEBANANA] = "GameBanana",
    [UI_MENU_MODS_GAMEBANANA_DESC] = "Bekijk Tears of the Kingdom-mods op GameBanana (browser).",
    [UI_MENU_MODS_TKMM] = "TKMM",
    [UI_MENU_MODS_TKMM_DESC] = "Tears of the Kingdom Mod Manager voor het samenvoegen van RomFS-mods (browser).",
    [UI_MENU_GROUP_MODS_ADV] = "Mods en code",
    [UI_MENU_MODS_REBUILD] = "Automatisch herbouwen",
    [UI_MENU_MODS_REBUILD_DESC] = "Open herbouwen automatisch als codemods of cheats veranderen.",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL] = "Code in alle mods uitschakelen",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC] = "Sla ExeFS-patches en plugins over en laad alleen RomFS-bestanden.",
    [UI_MENU_TEX_HEAP_EXTRA] = "Extra textuurgeheugen",
    [UI_MENU_TEX_HEAP_EXTRA_DESC] = "Extra geheugen voor grote HD-textuurpakketten (MiB).",
    [UI_MENU_AUDIO_PREFILL] = "Audiobuffer",
    [UI_MENU_AUDIO_PREFILL_DESC] = "Initiële vulling van de audiobuffer in milliseconden.",
    [UI_MENU_PAD_BACKGROUND] = "Gamepad zonder focus",
    [UI_MENU_PAD_BACKGROUND_DESC] = "Lees gamepadinvoer ook zonder vensterfocus. Automatisch uit onder Steam.",
    [UI_MENU_PCORE] = "Voorkeur voor P-cores",
    [UI_MENU_PCORE_DESC] = "Houd hoofd- en renderthreads op prestatiekernen bij hybride CPU's.",
    [UI_MENU_CONSOLE] = "Consolevenster tonen",
    [UI_MENU_CONSOLE_DESC] = "Toon een logconsole op Windows in plaats van het laadvenster.",
    [UI_MENU_ADDR_REPORT] = "GPU-adreskaart bij crash",
    [UI_MENU_ADDR_REPORT_DESC] = "Volg GPU-bufferadressen om device-lost (-4) crashes te diagnosticeren.",
    [UI_LW_REPORT] = "Rapport opslaan (.zip)",
    [UI_LW_REPORT_SAVED] = "Opgeslagen",
    [UI_LW_OLD_ADRENO_DRIVER] = "Het grafische stuurprogramma van deze Snapdragon-pc is te oud: het beeld kan fouten tonen en het scherm kan vastlopen. Installeer het grafische stuurprogramma van Qualcomm 31.0.121.0 of nieuwer.\n\nZet adreno_driver_warning = 0 in totk.ini om deze melding te verbergen.",
    [UI_MENU_BUG_REPORT] = "Foutrapport (.zip)",
    [UI_MENU_BUG_REPORT_DESC] = "Verpakt log, totk.ini, versie, hardware en modnamen in logs/ zonder saves of sleutels.",
    [UI_MENU_BUG_REPORT_DONE] = "Opgeslagen",
    [UI_CRASH_MODS_NOTE] = "(%d mod(s) actief — schakel ze uit in totk-config → Mods om te testen.)",
    [UI_CRASH_DEVICE_LOST_HEAD] = "GPU-apparaat verloren (-4)",
    [UI_CRASH_DEVICE_LOST_ADVICE] = "Werk het GPU-stuurprogramma bij, sluit OBS en schakel overlays en overklok uit.",
    [UI_CRASH_VRAM_OOM_HEAD] = "Te weinig videogeheugen (-2)",
    [UI_CRASH_VRAM_OOM_ADVICE] = "Schakel \"ASTC naar BC3 comprimeren\" (astc_bc = 1) in bij totk-config → Geavanceerd en verlaag resolutie/schaduwen.",
    [UI_CRASH_RAM_OOM_HEAD] = "Te weinig geheugen",
    [UI_CRASH_RAM_OOM_ADVICE] = "Sluit andere programma's en stel het Windows-wisselbestand in op Automatisch of 16 GB+.",
    [UI_CRASH_GPU_DRIVER_HEAD] = "Crash in GPU-stuurprogramma",
    [UI_CRASH_GPU_DRIVER_ADVICE] = "Werk het stuurprogramma bij, verwijder shader-cache en pipeline-cache en schakel Vulkan-overlays uit.",
    [UI_CRASH_NO_VULKAN_HEAD] = "Grafische opstartfout",
    [UI_CRASH_NO_VULKAN_ADVICE] = "Geen bruikbaar Vulkan 1.3-apparaat. Werk het stuurprogramma bij en controleer de GPU in totk-config → Scherm.",
    [UI_CRASH_GAME_FILES_HEAD] = "Spelbestanden ontbreken of beschadigd",
    [UI_CRASH_GAME_FILES_ADVICE] = "Bouw het spel opnieuw op met TotK-Setup vanaf een schone dump.",
    [UI_CRASH_MODS_HEAD] = "Mod- of pluginfout",
    [UI_CRASH_MODS_ADVICE] = "Controleer totk-config → Mods en voeg conflicterende RomFS-mods samen met TKMM.",
    [UI_CRASH_PROFILE_BUSY_HEAD] = "Profiel al in gebruik",
    [UI_CRASH_PROFILE_BUSY_ADVICE] = "Sluit het andere totk.exe-venster of kies een ander profiel.",
    [UI_CRASH_SAVE_ACCESS_HEAD] = "Kan saves niet schrijven",
    [UI_CRASH_SAVE_ACCESS_ADVICE] = "Controleer schijfruimte, verplaats uit OneDrive/Program Files en voeg antivirus-uitzondering toe.",
    [UI_CRASH_CPU_HEAD] = "Niet-ondersteunde CPU-instructies",
    [UI_CRASH_CPU_ADVICE] = "Bouw het spel opnieuw met TotK-Setup op deze pc.",
    [UI_CRASH_INTERNAL_HEAD] = "TotK Recomp is gestopt",
    [UI_CRASH_INTERNAL_ADVICE] = "Je saves zijn veilig. Klik \"Rapport opslaan (.zip)\" en voeg toe aan een GitHub-issue.",
