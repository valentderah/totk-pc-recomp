// French UI strings included into text_fr[] in runtime/ui_text.c.
    SWKBD("Saisie de texte", "Entrez un nom", "Cheval", "OK", "Annuler", "Manette : A = OK, B = Annuler"),

    [UI_MENU_TITLE] = "Paramètres",
    [UI_MENU_TAB_SCREEN] = "Écran",
    [UI_MENU_TAB_GAME] = "Jeu",
    [UI_MENU_TAB_MODS] = "Mods",
    [UI_MENU_TAB_SOUND] = "Son",
    [UI_MENU_TAB_CONTROLS] = "Commandes",
    [UI_MENU_TAB_AMIIBO] = "Amiibo",
    [UI_MENU_TAB_ADVANCED] = "Avancé",
    [UI_MENU_CONTINUE] = "Continuer",
    [UI_MENU_QUIT] = "Quitter le jeu",
    [UI_MENU_ON] = "Activé",
    [UI_MENU_OFF] = "Désactivé",
    [UI_MENU_AUTO] = "Automatique",
    [UI_MENU_DEFAULT_MARK] = "par défaut",
    [UI_MENU_AFTER_RESTART] = "après redémarrage",
    [UI_MENU_SET_BY_ENV] = "fixé par une variable d'environnement",
    [UI_MENU_SAVE_FAILED] = "impossible d'enregistrer les paramètres",
    [UI_MENU_VERSION] = "TotK Recomp %s, jeu %s",
    [UI_MENU_UPDATES] = "Mises à jour",
    [UI_MENU_UPDATE_DESC] = "Rechercher une nouvelle version de TotK Recomp et choisir un canal de mise à jour.",
    [UI_MENU_UPDATE_CHECK] = "Vérifier les mises à jour",
    [UI_MENU_UPDATE_STABLE] = "Stable",
    [UI_MENU_UPDATE_PREVIEW] = "Aperçu",
    [UI_MENU_UPDATE_CHECKING] = "Recherche de mises à jour...",
    [UI_MENU_UPDATE_CURRENT] = "Votre version est à jour.",
    [UI_MENU_UPDATE_AVAILABLE] = "Mise à jour disponible : %s",
    [UI_MENU_UPDATE_FAILED] = "Échec de la mise à jour. Vérifiez votre connexion et réessayez.",
    [UI_MENU_UPDATE_INSTALL] = "Mettre à jour",
    [UI_MENU_UPDATE_WARNING] = "Sauvegardez votre partie. Le jeu se fermera à la fin du téléchargement.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Téléchargement...",
    [UI_MENU_UPDATE_NOTES] = "Nouveautés",
    [UI_MENU_FULLSCREEN] = "Plein écran",
    [UI_MENU_FULLSCREEN_DESC] = "Le jeu remplit l'écran ; F11 bascule.",
    [UI_MENU_WINDOW_SIZE] = "Taille de la fenêtre",
    [UI_MENU_WINDOW_SIZE_DESC] = "Taille de la fenêtre du jeu hors plein écran.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Personnalisée",
    [UI_MENU_PRESENT] = "Présentation",
    [UI_MENU_PRESENT_DESC] = "Comment les images terminées arrivent à l'écran.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox",
    [UI_MENU_PRESENT_VSYNC] = "VSync",
    [UI_MENU_PRESENT_IMMEDIATE] = "Immédiat",
    [UI_MENU_PRESENT_IN_USE] = "utilisé : %s",
    [UI_MENU_GPU] = "Carte graphique",
    [UI_MENU_GPU_DESC] = "Le périphérique Vulkan qui dessine le jeu.",
    [UI_MENU_GPU_AUTO] = "Automatique",
    [UI_MENU_PERF_OVERLAY] = "Affichage des performances",
    [UI_MENU_PERF_OVERLAY_DESC] = "Images par seconde en haut à droite. Complet ajoute les temps d'image avec un "
                                  "graphique, la charge du CPU, du GPU et de la mémoire, les températures et les "
                                  "attentes du thread de rendu. F10 fait défiler les modes.",
    [UI_MENU_PERF_OFF] = "Désactivé",
    [UI_MENU_PERF_FPS] = "IPS",
    [UI_MENU_PERF_FULL] = "Complet",
    [UI_PERF_LINE_FPS] = "%.0f IPS",
    [UI_PERF_LINE_FPS_GEN] = "%.0f IPS dessinées, %.0f affichées",
    [UI_MENU_GRAPHICS] = "Image",
    [UI_MENU_OUTPUT_RES] = "Résolution du jeu",
    [UI_MENU_OUTPUT_RES_DESC] = "La taille dans laquelle le jeu dessine son image et son interface. Au-delà de 1920 x "
                                "1080, le jeu demande plus de mémoire vidéo et de temps GPU. Un format plus large "
                                "(21:9) élargit le champ de la caméra et place le HUD dans les coins de l'écran ; un "
                                "format plus haut (16:10, Steam Deck) le place sur les bords haut et bas.",
    [UI_MENU_HUD_WIDTH] = "Largeur du HUD",
    [UI_MENU_HUD_WIDTH_DESC] = "Sur un écran plus large que 16:9, l'écart entre les côtés gauche et droit du HUD. "
                               "Plein écran les place aux bords de l'écran ; 21:9 ou 16:9 garde le HUD au milieu de "
                               "l'écran, dans une zone de cette forme. Une disposition manquante est créée en "
                               "arrière-plan et utilisée après un redémarrage.",
    [UI_MENU_HUD_WIDTH_FULL] = "Plein écran",
    [UI_MENU_RENDER_SCALE] = "Échelle du rendu 3D",
    [UI_MENU_RENDER_SCALE_DESC] = "Taille de la scène 3D par rapport à la résolution du jeu ; le FSR du jeu la met à "
                                  "cette taille. Au-delà de 100 %, les bords crénelés sont lissés "
                                  "(suréchantillonnage) au prix d'un coût GPU élevé.",
    [UI_MENU_RENDER_SCALE_GAME] = "Jeu (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Résolution dynamique",
    [UI_MENU_DYNAMIC_RES_DESC] = "Permet au jeu de réduire la scène 3D à 90 ou 80 %. Il en juge d'après une "
                                 "estimation faite pour la Switch qui ignore votre GPU, si bien que les scènes "
                                 "étendues baissent même sur un PC rapide. Désactivé garde l'échelle du rendu 3D.",
    [UI_MENU_UPSCALER] = "Mise à l'échelle vers la fenêtre",
    [UI_MENU_UPSCALER_DESC] = "Comment l'image est agrandie quand la fenêtre est plus grande que la résolution du "
                              "jeu. FSR garde les bords et les détails plus nets que le bilinéaire.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1",
    [UI_MENU_UPSCALER_BILINEAR] = "Bilinéaire",
    [UI_MENU_ASPECT] = "Forme de l'image",
    [UI_MENU_ASPECT_DESC] = "Quand la forme de la fenêtre diffère de celle de la résolution du jeu (une image 16:9 "
                            "sur un écran 21:9) : garder la forme de l'image avec des bandes noires, ou l'étirer sur "
                            "la fenêtre.",
    [UI_MENU_ASPECT_FIT] = "Bandes noires",
    [UI_MENU_ASPECT_STRETCH] = "Étirer",
    [UI_MENU_MOVIE_ASPECT] = "Forme des vidéos",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Quand la résolution du jeu n'est pas en 16:9 : garder la forme propre des vidéos "
                                  "des cinématiques avec des bandes noires, ou les étirer sur toute l'image. "
                                  "S'applique à partir de la vidéo suivante.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Bandes noires",
    [UI_MENU_MOVIE_ASPECT_STRETCH] = "Étirer",
    [UI_MENU_FOV] = "Champ de vision",
    [UI_MENU_FOV_DESC] = "La part du monde que montre la caméra, en pourcentage de celle du jeu. Version 1.4.3 du jeu "
                         "uniquement.",
    [UI_MENU_VERT_PLUS] = "Garder la largeur 16:9",
    [UI_MENU_VERT_PLUS_DESC] = "Sur les écrans plus étroits que 16:9 (Steam Deck, 16:10, 4:3), la caméra montre la même largeur du monde qu'en 16:9, et davantage au-dessus et en dessous. Sans effet en 16:9 ou plus large.",
    [UI_MENU_SHADOW_RES] = "Taille de la carte d'ombres",
    [UI_MENU_SHADOW_RES_DESC] = "Taille de la carte d'ombres du soleil. La taille du jeu change avec la vue, jusqu'à "
                                "environ 400 près du sol, si bien que les ombres des feuilles paraissent pixelisées "
                                "et sautent ; une taille fixe les garde stables et plus nettes. Au-delà de 1024, les "
                                "ombres coûtent plus de temps GPU et de mémoire vidéo.",
    [UI_MENU_SHADOW_RES_GAME] = "Jeu (variable)",
    [UI_MENU_ANISO] = "Filtrage des textures",
    [UI_MENU_ANISO_DESC] = "Filtrage anisotrope des textures : le sol, les routes et les murs vus sous un angle "
                           "rasant restent nets au loin au lieu de devenir flous. Jeu : le niveau que demande le jeu, "
                           "comme sur la Switch.",
    [UI_MENU_ANISO_GAME] = "Jeu",
    [UI_MENU_LOD_STEADY] = "Détails stables sous charge",
    [UI_MENU_LOD_STEADY_DESC] = "Ignore le mécanisme du jeu qui réduit les détails des modèles et des textures quand "
                                "la fréquence d'images baisse, comme le fait le mod d'émulateur Disable LOD Quality "
                                "Reduction. Versions 1.1.0, 1.2.1 et 1.4.3 du jeu. Laissez-le désactivé sur les PC peu "
                                "puissants : cette baisse y maintient la fréquence d'images.",
    [UI_MENU_SHARPNESS] = "Netteté FSR",
    [UI_MENU_SHARPNESS_DESC] = "Accentuation après la mise à l'échelle FSR ; 0 la désactive.",
    [UI_MENU_COLOR] = "Couleur",
    [UI_MENU_COLOR_PRESET] = "Profil de couleur",
    [UI_MENU_COLOR_PRESET_DESC] = "Règle les quatre valeurs ci-dessous. Vif : plus de contraste et de saturation, "
                                  "ombres un peu éclaircies (pour les écrans OLED). Clarté : un peu plus de "
                                  "contraste, de saturation et de luminosité. Modifier une valeur passe le profil en "
                                  "Personnalisé. Le HUD change avec l'image ; ce menu, non.",
    [UI_MENU_COLOR_DEFAULT] = "Celui du jeu",
    [UI_MENU_COLOR_VIVID] = "Vif (OLED)",
    [UI_MENU_COLOR_CLARITY] = "Clarté",
    [UI_MENU_COLOR_CUSTOM] = "Personnalisé",
    [UI_MENU_COLOR_BRIGHTNESS] = "Luminosité",
    [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Ajoutée à chaque couleur ; 0 la laisse inchangée.",
    [UI_MENU_COLOR_CONTRAST] = "Contraste",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Éloigne les couleurs du gris moyen (au-delà de 100 %) ou les en rapproche ; 100 "
                                    "% les laisse inchangées.",
    [UI_MENU_COLOR_SATURATION] = "Saturation",
    [UI_MENU_COLOR_SATURATION_DESC] = "Intensité des couleurs par rapport au gris ; 100 % la laisse inchangée.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "En dessous de 1, éclaircit les tons sombres et moyens, au-dessus de 1, les "
                                 "assombrit ; 1 les laisse inchangés.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "Sortie HDR",
    [UI_MENU_HDR_DESC] = "Hautes lumières éclatantes sur un écran HDR. Demande le HDR activé dans Windows (« Utiliser "
                         "le HDR ») ou un compositeur Wayland avec gestion des couleurs ; sinon l'image reste en SDR. "
                         "S'applique après un redémarrage. Le profil de couleur ci-dessus est pour le SDR et n'est "
                         "pas utilisé en HDR.",
    [UI_MENU_HDR_PEAK] = "Luminosité maximale",
    [UI_MENU_HDR_PEAK_DESC] = "Le pic de votre écran en nits ; les hautes lumières les plus vives s'arrêtent là.",
    [UI_MENU_HDR_GAME] = "Luminosité du jeu",
    [UI_MENU_HDR_GAME_DESC] = "Nits du blanc de l'image (blanc papier). 203 est la référence HDR ; augmentez-la dans "
                              "une pièce lumineuse.",
    [UI_MENU_HDR_UI] = "Luminosité du HUD et du menu",
    [UI_MENU_HDR_UI_DESC] = "Nits du blanc du HUD et de ce menu.",
    [UI_MENU_HDR_HUE] = "Teinte des hautes lumières",
    [UI_MENU_HDR_HUE_DESC] = "Les couleurs vives comme le feu et les étincelles tirent vers le blanc comme dans "
                             "l'image SDR du jeu, en accord avec la lumière qu'elles projettent ; 0 les garde "
                             "entièrement saturées.",
    [UI_MENU_SHADOW_SCALE] = "Résolution des ombres",
    [UI_MENU_SHADOW_SCALE_DESC] = "Dessine les cartes d'ombres du soleil ce nombre de fois plus grandes de chaque "
                                  "côté que les 960x960 du jeu : bords d'ombres et ombres des feuilles plus nets. "
                                  "Prend effet au prochain démarrage.",
    [UI_MENU_PCSS] = "Ombres douces",
    [UI_MENU_PCSS_DESC] = "Ombres du soleil nettes là où un objet touche le sol et plus douces à mesure que l'ombre "
                          "s'éloigne (PCSS). 0 garde le filtre du jeu. Prend effet au prochain démarrage.",
    [UI_MENU_CONTACT_SHADOWS] = "Ombres de contact",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Petites ombres du soleil que les cartes d'ombres manquent : aux pieds, sous les "
                                     "pierres, dans l'herbe et les plis. Calculées à l'écran après l'éclairage. Prend "
                                     "effet au prochain démarrage.",
    [UI_MENU_SHADOW_RANGE] = "Portée des cascades d'ombres",
    [UI_MENU_SHADOW_RANGE_DESC] = "Éloigne les paliers où les ombres deviennent plus douces (20, 40, 80 et 160 m dans "
                                  "le jeu). Étale la carte d'ombres sur plus de terrain : augmentez aussi la "
                                  "résolution des ombres. Prend effet au prochain démarrage.",
    [UI_MENU_GRASS_RANGE] = "Portée de l'herbe",
    [UI_MENU_GRASS_RANGE_DESC] = "Jusqu'où l'herbe pousse autour de la caméra (dans le jeu : 62,5 m). Plus haut garde "
                                 "l'herbe des prairies plus loin au lieu de la faire pousser juste devant vous ; plus "
                                 "bas en dessine moins. Dans la version 1.4.3 du jeu, il recule aussi l'endroit où les "
                                 "brins d'herbe apparaissent : ils portent la racine carrée du réglage plus loin (deux "
                                 "fois plus loin à 400 %), et les valeurs élevées dessinent plus d'herbe lointaine, ce "
                                 "qui coûte du temps CPU et GPU. Prend effet au prochain démarrage.",
    [UI_MENU_GRASS_FADE] = "Apparition progressive de l'herbe",
    [UI_MENU_GRASS_FADE_DESC] = "L'herbe proche, les fleurs et les petites pierres apparaissent peu à peu quand vous "
                                "approchez. Dans le jeu, elles surgissent d'un coup. Version 1.4.3 du jeu uniquement.",
    [UI_MENU_DRAW_DISTANCE] = "Distance de rendu",
    [UI_MENU_DRAW_DISTANCE_DESC] = "Jusqu'où le jeu garde le décor statique (objets de terrain, arbres, rochers, ruines, grottes). "
                                   "Plus haut met à l'échelle les rayons d'affichage et de chargement (1,20x, 1,35x, 1,50x) et "
                                   "élargit la bande LOD moyenne (50 -> 60, 70, 80 m). Rayon d'affichage max 1000 m ; rayon "
                                   "de chargement au moins 20 m au-delà et max 1050 m. Prend effet au prochain démarrage.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Subtil (1,20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Équilibré (1,35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Étendu (1,50x)",
    [UI_MENU_DLSS_PRESET] = "Modèle DLSS",
    [UI_MENU_DLSS_PRESET_DESC] = "Le modèle DLSS utilisé. Automatique suit les conseils de NVIDIA pour chaque mode : "
                                 "K pour DLAA, Qualité et Équilibré, M pour Performance, L pour Ultra Performance. J "
                                 ": un peu moins de traînées derrière les personnages en mouvement, un peu plus de "
                                 "scintillement. K : le modèle le plus net dans tous les modes. M : le modèle le plus "
                                 "récent de NVIDIA, plus stable, plus coûteux sur les cartes RTX 20 et 30. L : le "
                                 "modèle que NVIDIA règle pour Ultra Performance. S'applique immédiatement.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatique",
    [UI_MENU_DLSS_PRESET_K] = "K (le plus net)",
    [UI_MENU_DLSS_PRESET_J] = "J (moins de traînées)",
    [UI_MENU_DLSS_PRESET_M] = "M (le plus stable, plus lent)",
    [UI_MENU_DLSS_PRESET_L] = "L (pour Ultra Performance)",
    [UI_MENU_DLSS_CHARS] = "Traînées DLSS des personnages",
    [UI_MENU_DLSS_CHARS_DESC] = "Réduit les légères traînées derrière les personnages et les animaux en mouvement et "
                                "ce qu'ils tiennent : DLSS y reprend moins des images précédentes. Un niveau plus "
                                "fort retire davantage de traînées et laisse ces bords un peu moins lisses. "
                                "S'applique immédiatement.",
    [UI_MENU_DLSS_CHARS_OFF] = "Désactivé",
    [UI_MENU_DLSS_CHARS_LIGHT] = "Léger",
    [UI_MENU_DLSS_CHARS_MEDIUM] = "Moyen",
    [UI_MENU_DLSS_CHARS_FULL] = "Complet",
    [UI_MENU_DLSS] = "Mode de l'upscaler",
    [UI_MENU_DLSS_DESC] = "Natif lisse les bords de la scène 3D en pleine résolution. Qualité, Équilibré, Performance "
                          "et Ultra Performance la dessinent à 67, 58, 50 et 33 % avant de laisser l'upscaler (DLSS "
                          "ou FSR 3.1) l'agrandir, ce qui économise du temps GPU ; ils remplacent l'échelle du rendu "
                          "3D. S'applique immédiatement.",
    [UI_MENU_DLSS_DLAA] = "Natif",
    [UI_MENU_DLSS_QUALITY] = "Qualité",
    [UI_MENU_DLSS_BALANCED] = "Équilibré",
    [UI_MENU_DLSS_PERFORMANCE] = "Performance",
    [UI_MENU_DLSS_ULTRA] = "Ultra Performance",
    [UI_MENU_FXAA] = "Anticrénelage du jeu (FXAA)",
    [UI_MENU_FXAA_DESC] = "Le lissage des bords FXAA du jeu. Il floute un peu les détails fins ; avec DLAA, il n'est "
                          "pas nécessaire.",
    [UI_MENU_REFLEX] = "Faible latence",
    [UI_MENU_REFLEX_DESC] = "Réduit la latence du système. Activé utilise NVIDIA Reflex (VK_NV_low_latency2) ; Activé + Boost maintient aussi les fréquences du GPU NVIDIA élevées dans les scènes limitées par le CPU. Automatique utilise Reflex sur NVIDIA et AMD Anti-Lag 2 (VK_AMD_anti_lag) sur AMD. S'applique après un redémarrage.",
    [UI_MENU_REFLEX_AUTO] = "Automatique",
    [UI_MENU_REFLEX_OFF] = "Désactivé",
    [UI_MENU_REFLEX_ON] = "Activé",
    [UI_MENU_REFLEX_BOOST] = "Activé + Boost",
    [UI_MENU_SCENE_UPSCALER] = "Upscaler de la scène 3D",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Un upscaler temporel pour la scène 3D : des bords plus lisses et moins de "
                                    "scintillement, et dans un mode en dessous de Natif, il dessine la scène plus "
                                    "petite puis l'agrandit, ce qui économise du temps GPU. NVIDIA DLSS demande un "
                                    "GPU NVIDIA RTX et " DLSS_FILE " à côté de " EXE_FILE " ; AMD FSR 3.1 fonctionne "
                                    "sur tout GPU. Désactivé garde la mise à l'échelle du jeu et son FXAA. Le HUD "
                                    "n'est pas touché ; la mise à l'échelle vers la fenêtre et la netteté ci-dessus "
                                    "adaptent toujours l'image du jeu à la fenêtre. S'applique après un redémarrage.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "Désactivé",
    [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS : demande un GPU NVIDIA RTX",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS : " DLSS_FILE " manquant",
    [UI_MENU_FSR_SHARPNESS] = "Netteté FSR",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Netteté de la scène 3D après AMD FSR 3.1 ou FSR 4 ; 0 la désactive.",
    [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4 : non proposé pour ce GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4 : les bibliothèques FSR d'AMD sont absentes",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4 : Windows uniquement",
    [UI_MENU_SCENE_UPSCALER_XESS] = "Intel XeSS",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_GPU] = "XeSS : non proposé pour ce GPU",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_DLL] = "XeSS : la bibliothèque libxess.dll est absente",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_OS] = "XeSS : Windows uniquement",
    [UI_MENU_FPS_LIMIT] = "Limite d'images par seconde",
    [UI_MENU_FPS_LIMIT_DESC] = "Le nombre maximal d'images par seconde que dessine le jeu. Au-delà de 60, c'est "
                               "expérimental et demande « Vitesse du jeu selon l'horloge ».",
    [UI_MENU_FPS_30] = "30 IPS",
    [UI_MENU_FPS_40] = "40 IPS",
    [UI_MENU_FPS_45] = "45 IPS",
    [UI_MENU_FPS_60] = "60 IPS",
    [UI_MENU_FPS_72] = "72 IPS",
    [UI_MENU_FPS_80] = "80 IPS",
    [UI_MENU_FPS_90] = "90 IPS",
    [UI_MENU_FPS_120] = "120 IPS",
    [UI_MENU_FPS_144] = "144 IPS",
    [UI_MENU_FPS_DISPLAY] = "Fréquence de l'écran",
    [UI_MENU_FPS_DISPLAY_HZ] = "Fréquence de l'écran (%.0f Hz)",
    [UI_MENU_FRAME_QUEUE] = "File d'images",
    [UI_MENU_FRAME_QUEUE_DESC] = "Le jeu commence une image pendant que la précédente attend son tour à l'écran : "
                                 "bien moins d'images perdues à la limite, jusqu'à une image de latence en plus. "
                                 "S'applique immédiatement.",
    [UI_MENU_FRAME_GEN] = "Génération d'images",
    [UI_MENU_FRAME_GEN_OFF] = "Désactivé",
    [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Une image générée entre chaque paire d'images que dessine le jeu : deux fois plus "
                               "d'images à l'écran, le jeu à la moitié de la limite d'images et les commandes environ "
                               "une demi-image plus tard. Pour les écrans de 120 Hz et plus. Pas avec le HDR. "
                               "S'applique immédiatement.",
    [UI_MENU_REALTIME] = "Vitesse du jeu selon l'horloge",
    [UI_MENU_REALTIME_DESC] = "Fait avancer le jeu en temps réel, pour qu'une image lente ne ralentisse pas le jeu.",
    [UI_MENU_CLOTH_REALTIME] = "Tissus selon l'horloge",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Fait aussi avancer les tissus et les cheveux en temps réel.",
    [UI_MENU_HIGHFPS_FIX] = "Corrections pour hautes fréquences",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corrige la physique qui se dérègle au-delà de 30 images par seconde, et les objets "
                                 "qui restent transparents ou invisibles au-delà de 60.",
    [UI_MENU_CLIMB_FIX] = "Correctif d'escalade",
    [UI_MENU_CLIMB_FIX_DESC] = "Garde l'escalade des parois et des échelles à pleine vitesse au-delà de 60 images par "
                               "seconde, pour que Link atteigne le sommet.",
    [UI_MENU_GAME_LANG] = "Langue du jeu",
    [UI_MENU_GAME_LANG_DESC] = "Langue des textes et des voix du jeu.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatique",
    [UI_MENU_OPERATION_MODE] = "Mode de la console",
    [UI_MENU_OPERATION_MODE_DESC] = "Si le jeu se croit en mode TV ou en mode portable.",
    [UI_MENU_MODE_DOCKED] = "Mode TV",
    [UI_MENU_MODE_HANDHELD] = "Mode portable",
    [UI_MENU_ASSUME_FOCUS] = "Continuer en arrière-plan",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Activé (par défaut), le jeu continue pendant que vous êtes dans une autre fenêtre, "
                                  "et le clavier reste muet jusqu'au retour de la fenêtre au premier plan. Désactivé, "
                                  "il se met en pause quand sa fenêtre perd le focus, comme sur la Switch quand on "
                                  "appuie sur Home ; un chargement interrompu ainsi peut se bloquer définitivement.",
    [UI_MENU_SAVE_PROFILE] = "Profil de sauvegarde", [UI_MENU_PLAYER] = "Joueur %d",
    [UI_MENU_SAVE_PROFILE_DESC] = "Chaque joueur a ses propres sauvegardes, sauvegardes rapides et temps de jeu. Changer de profil relance le jeu.",
    [UI_MENU_PLAY_TIME] = "Temps de jeu",
    [UI_MENU_PLAY_TIME_DESC] = "Le temps passé dans le jeu sur toutes les sessions, compté tant que la fenêtre du jeu "
                               "a le focus et que le jeu dessine des images. Conservé dans playtime.txt dans le "
                               "dossier du profil, à côté des sauvegardes.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min",
    [UI_MENU_PLAY_TIME_SESSION] = "cette session : %s",
    [UI_MENU_MODS_BUILTIN] = "Intégrés au portage",
    [UI_MENU_MODS_INSTALLED] = "Mods installés",
    [UI_MENU_MODS_NONE] = "Aucun mod pour l'instant. Décompressez un mod dans le dossier mods, un dossier par mod "
                          "avec son dossier romfs à l'intérieur, puis redémarrez le jeu. TKMM peut aussi y exporter "
                          "ses mods fusionnés dans un dossier.",
    [UI_MENU_MODS_OPEN] = "Ouvrir le dossier des mods",
    [UI_MENU_MODS_OPEN_DESC] = "Affiche le dossier où le jeu charge les mods. Il est créé s'il manque.",
    [UI_MENU_MODS_ROW_DESC] = "Fichiers du jeu remplacés : %u. Nouveaux fichiers ajoutés : %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u de ses fichiers viennent de %s, placé plus haut dans la liste.",
    [UI_MENU_MODS_MOVE_HINT] = "Le bouton du haut ou Ctrl+Haut le monte, le bouton de gauche ou Ctrl+Bas le descend. "
                               "Quand deux mods modifient le même fichier, celui du dessus l'emporte. Les changements "
                               "s'appliquent après un redémarrage.",
    [UI_MENU_MODS_EMPTY] = "Ce dossier ne contient aucun fichier romfs, exefs ou cheats.",
    [UI_MENU_MODS_SUBSDK] = "Ce mod apporte son propre code de jeu (un plugin subsdk ou un main remplacé). Le portage "
                            "ne peut pas charger de modules de code, donc tout le mod reste désactivé.",
    [UI_MENU_MODS_EXEFS_LATER] = "Ce mod modifie le code du jeu (exefs). Le jeu intègre les correctifs à son prochain "
                                 "démarrage (une reconstruction de quelques minutes) ; d'ici là, tout le mod reste "
                                 "désactivé.",
    [UI_MENU_MODS_CHEATS] = "Codes de triche : %d. Activez-les dans l'onglet Triches.",
    [UI_MENU_MODS_CHEATS_FILE] = "Les codes de triche de cette version du jeu sont lus au démarrage depuis cheats\\%s "
                                 "dans ce mod.",
    [UI_MENU_MODS_BAD_NAME] = "Le nom du dossier contient |, que la liste des mods utilise entre les noms. Renommez "
                              "le dossier.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u de ses fichiers sont faits pour une autre version du jeu et sont ignorés. "
                                   "Cherchez une version de ce mod faite pour votre version du jeu.",
    [UI_MENU_MODS_UNUSED] = "non utilisé",
    [UI_MENU_MODS_FPS60] = "Correctif 60 IPS",
    [UI_MENU_MODS_FPS60_DESC] = "Le correctif du portage pour 60 images par seconde. Réglez-le avec la limite "
                                "d'images par seconde dans l'onglet Jeu.",
    [UI_MENU_MODS_RES] = "Correctif de résolution",
    [UI_MENU_MODS_RES_DESC] = "Le correctif du portage pour les résolutions au-delà de 1080p. Réglez-le avec la "
                              "résolution du jeu dans l'onglet Écran.",
    [UI_MENU_MODS_QUICKMENU] = "Correction du menu rapide",
    [UI_MENU_MODS_QUICKMENU_DESC] = "La correction du portage pour le fond noir des menus d'armes, de boucliers et de "
                                    "matériaux à 60 IPS.",
    [UI_MENU_VOLUME] = "Volume",
    [UI_MENU_VOLUME_DESC] = "Volume général du jeu.",
    [UI_MENU_VOLUME_MUSIC] = "Volume de la musique",
    [UI_MENU_VOLUME_MUSIC_DESC] = "Volume de la musique de fond.",
    [UI_MENU_VOLUME_SFX] = "Volume des effets",
    [UI_MENU_VOLUME_SFX_DESC] = "Volume des effets sonores.",
    [UI_MENU_VOLUME_VOICE] = "Volume des voix",
    [UI_MENU_VOLUME_VOICE_DESC] = "Volume des voix des personnages.",
    [UI_MENU_AUDIO_CHANNELS] = "Haut-parleurs",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Sortie stéréo ou surround 5.1. Automatique choisit 5.1 quand la configuration "
                                    "des haut-parleurs de Windows a six canaux ou plus. S'applique après un "
                                    "redémarrage.",
    [UI_MENU_CHANNELS_AUTO] = "Automatique",
    [UI_MENU_CHANNELS_STEREO] = "Stéréo",
    [UI_MENU_CHANNELS_51] = "Surround 5.1",
    [UI_MENU_AUDIO_DEVICE] = "Périphérique de sortie",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Où le son est joué. Par défaut du système suit le périphérique par défaut de "
                                  "Windows. Un périphérique choisi qui est débranché cède la place à celui par défaut "
                                  "du système jusqu'à son retour. S'applique immédiatement.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "Par défaut du système",
    [UI_MENU_MOTION] = "Commandes par mouvement",
    [UI_MENU_MOTION_DESC] = "Visée avec le gyroscope de la manette.",
    [UI_MENU_GYRO_CALIBRATION] = "Calibrage du gyroscope",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Soustrait la dérive au repos de la manette, mesurée avec la ligne de calibrage "
                                      "ci-dessous. Les valeurs mesurées restent enregistrées quand ce réglage est "
                                      "désactivé.",
    [UI_MENU_GYRO_CALIBRATE] = "Calibrer le gyroscope",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Mesure la dérive au repos du gyroscope et la retire. Posez la manette ou "
                                    "tenez-la immobile pendant deux secondes.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Calibrage...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, calibré",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Échec du calibrage",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "La manette a bougé : tenez-la immobile et réessayez",
    [UI_MENU_GYRO_AUTO_BIAS] = "Apprentissage de la dérive au repos",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Apprend la dérive restante du gyroscope chaque fois que la manette repose "
                                    "immobile sur une table, et la soustrait. Pour une visée à l'arc qui glisse "
                                    "lentement même après le calibrage. Une manette tenue en main n'est pas prise en "
                                    "compte. Expérimental.",
    [UI_MENU_RUMBLE_STRENGTH] = "Intensité des vibrations",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "La force des vibrations de la manette.",
    [UI_MENU_RUMBLE_CURVE] = "Courbe des vibrations",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Des valeurs plus basses renforcent les vibrations faibles.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Vibration des gâchettes (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Fait aussi vibrer les gâchettes d'une manette Xbox.",
    [UI_MENU_PERF_OVERLAY_PAD] = "Raccourci de l'overlay de performances",
    [UI_MENU_PERF_OVERLAY_PAD_DEFAULT] = "Par défaut (L3 + R3)",
    [UI_MENU_GROUP_SHORTCUTS] = "Raccourcis",
    [UI_MENU_PAD_GUIDE] = "Home / Guide",
    [UI_MENU_MENU_KEY] = "Touche du menu des paramètres",
    [UI_MENU_MENU_KEY_DESC] = "Touche clavier pour ouvrir et fermer le menu des paramètres. Suppr la désactive.",
    [UI_MENU_MENU_ESC] = "Échap ouvre le menu",
    [UI_MENU_MENU_ESC_DESC] = "Désactivé, Échap n'ouvre pas le menu et ne libère pas le curseur en jeu. Échap ferme toujours un menu ouvert.",
    [UI_MENU_MENU_PAD] = "Bouton du menu des paramètres",
    [UI_MENU_MENU_PAD_DESC] = "Bouton ou combinaison de la manette pour ouvrir et fermer le menu des paramètres.",
    [UI_MENU_PERF_OVERLAY_KEY] = "Touche de l'overlay de performances",
    [UI_MENU_PERF_OVERLAY_KEY_DESC] = "Touche clavier pour alterner l'overlay de performances (Désactivé, IPS, Complet). Suppr la désactive.",
    [UI_MENU_PERF_OVERLAY_PAD_DESC] = "Par défaut : appuyer sur les deux sticks fait défiler l'overlay. Désactivé : "
                                     "les deux clics sont transmis au jeu normalement. F10 reste disponible.",
    [UI_MENU_PAD_LAYOUT] = "Disposition des boutons",
    [UI_MENU_PAD_LAYOUT_DESC] = "Quel bouton est A. Nintendo : celui de droite, comme sur une Switch. Xbox : celui du "
                                "bas, comme indiqué sur une manette Xbox (croix sur une manette PlayStation). "
                                "Automatique choisit Nintendo pour les manettes aux inscriptions Nintendo et Xbox "
                                "pour les autres. La manette affichée dans les indications du jeu se règle dans "
                                "Icônes des boutons.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatique",
    [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A à droite)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A en bas)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "utilisé : %s",
    [UI_MENU_PROMPTS] = "Icônes des boutons",
    [UI_MENU_PROMPTS_DESC] = "La manette dont les indications du jeu montrent les boutons. Nintendo : celles du jeu. "
                             "Xbox : LB, RB, LT, RT, Menu, Affichage et une croix directionnelle, et A, B, X et Y "
                             "tels qu'inscrits sur le bouton qu'actionne la disposition ci-dessus (avec Nintendo (A à "
                             "droite), le bouton de droite porte l'inscription B, donc les indications pour A "
                             "montrent B). PlayStation : les symboles d'une manette PlayStation (○ × △ □, L1, R1, L2, "
                             "R2, Options et Share), sur le bouton qu'actionne la disposition ci-dessus. PC : les "
                             "touches et boutons de souris de la disposition du clavier par défaut (E, Maj, Espace, "
                             "clic gauche...) et la souris pour la caméra. Le jeu lit ses indications au démarrage, "
                             "elles changent donc après un redémarrage. Elles font partie des fichiers du jeu, donc "
                             "un bouton réattribué dans Commandes garde son ancienne indication à l'écran.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo",
    [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation",
    [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_AUTO] = "Automatique",
    [UI_MENU_PROMPTS_LIVE] = "En direct (l'appareil utilisé)",
    [UI_MENU_PROMPTS_MISSING] = "fichiers d'icônes manquants : relancez l'installation",
    [UI_MENU_PROMPTS_FAILED] = "fichiers d'icônes endommagés : relancez l'installation",
    [UI_MENU_PROMPTS_RESTART] = "les icônes changent après redémarrage",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "désactivé si la résolution du jeu n'est pas en 16:9",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "aucune disposition pour cette forme : relancez l'installation",
    [UI_MENU_OUTPUT_RES_PREPARING] = "disposition en cours de création en arrière-plan ; utilisée au prochain "
                                     "démarrage",
    [UI_MENU_PROMPTS_PREPARING] = "fichiers d'icônes en cours de création en arrière-plan ; utilisés au prochain "
                                  "démarrage",
    [UI_MENU_PREPARE_RETRY] = "Réessayer",
    [UI_MENU_PREPARE_RETRY_DESC] = "Relance les outils de l'installation pour créer en arrière-plan la disposition "
                                   "d'interface ou les fichiers d'icônes des boutons manquants. Le jeu continue de "
                                   "tourner ; il les utilise dès son prochain démarrage.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "les outils de l'installation n'ont pas démarré : relancez l'installation",
    [UI_MENU_PROMPTS_OFF_MODS] = "désactivé : un mod RomFS remplace leurs fichiers",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "désactivé tant que TOTK_ROMFS_PATCHES est défini",
    [UI_MENU_RESTART] = "Redémarrer maintenant",
    [UI_MENU_RESTART_DESC] = "Ferme le jeu et le relance avec les nouvelles icônes. La progression depuis votre "
                             "dernière sauvegarde est perdue.",
    [UI_MENU_RESTART_CONFIRM] = "Redémarrer le jeu maintenant ? La progression depuis votre dernière sauvegarde est "
                                "perdue.",
    [UI_MENU_RESTART_YES] = "Redémarrer",
    [UI_MENU_RESTART_SAVING] = "Le jeu sauvegarde : le redémarrage sera possible dans un instant.",
    [UI_MENU_GROUP_STICKS] = "Sticks analogiques",
    [UI_MENU_LSTICK_DEADZONE] = "Zone morte du stick gauche",
    [UI_MENU_RSTICK_DEADZONE] = "Zone morte du stick droit",
    [UI_MENU_STICK_DEADZONE_DESC] = "Jusqu'où un stick doit bouger avant que le jeu le remarque. Augmentez-la si le "
                                    "personnage ou la caméra bouge tout seul : lâchez le stick, lisez « stick actuel "
                                    "» et réglez la zone morte quelques pour cent au-dessus.",
    [UI_MENU_STICK_DEADZONE_NOW] = "stick actuel : %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Caméra à la souris",
    [UI_MENU_MOUSE_MODE_DESC] = "Direct : la caméra tourne selon le déplacement de la souris, comme dans un jeu PC, "
                                "sans zone morte ni courbe de stick. Émulation du stick : la souris agit comme le stick droit.",
    [UI_MENU_MOUSE_STICK] = "Émulation du stick",
    [UI_MENU_MOUSE_DIRECT] = "Direct",
    [UI_MENU_MENU_CURSOR] = "Souris dans les menus du jeu",
    [UI_MENU_MENU_CURSOR_DESC] = "Dans les menus du jeu lui-même (écran titre, inventaire, boutiques, choix de "
                                 "dialogue), le pointeur s'affiche : l'élément en dessous est sélectionné, le clic "
                                 "gauche confirme, le clic droit revient en arrière. Seulement si la souris ou une "
                                 "touche a servi en dernier, si bien qu'une manette voit les menus inchangés (jeu "
                                 "1.4.3).",
    [UI_MENU_MAP_CLICK] = "Clic gauche sur la carte",
    [UI_MENU_MAP_CLICK_DESC] = "Sur la carte de la tablette de Purah, le bouton gauche de la souris appuie sur A au "
                               "curseur de la carte au lieu du bouton qui lui est attribué (Y par défaut). Demande "
                               "Souris dans les menus du jeu (jeu 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Clics dans les dialogues",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "Quand une boîte de dialogue est ouverte, le clic gauche appuie sur B (il fait "
                                    "avancer le texte et saute son défilement) et le clic droit sur A, au lieu des "
                                    "boutons qui leur sont attribués (Y par défaut, qui ouvre l'historique des "
                                    "dialogues, et ZL). Les choix de dialogue gardent le pointeur : le clic gauche "
                                    "choisit (jeu 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Pointeur du jeu",
    [UI_MENU_POINTER_IMAGE_DESC] = "Quand le curseur n'est pas capturé (menus du jeu, ce menu, après Échap), la "
                                   "fenêtre affiche sa propre pointe de flèche dorée au lieu de la flèche du système, "
                                   "à la taille de l'échelle de l'écran.",
    [UI_GAME_EXIT] = "Quitter vers le bureau",
    [UI_GAME_EXIT_CONFIRM] = "Quitter vers le bureau ?\nLa progression depuis la dernière sauvegarde sera perdue.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Quitter vers le bureau ?",
    [UI_GAME_EXIT_YES] = "Quitter",
    [UI_MENU_EXIT_BUTTONS] = "Quitter vers le bureau dans les menus du jeu",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Affiche « Quitter vers le bureau » dans l'onglet Système du menu pause (au-dessus du retour "
        "à l'écran titre) et en bas du menu titre, là où une Switch 2 sans le pack d'amélioration "
        "affiche Nintendo Switch 2 Edition. Demande d'abord, puis ferme le jeu comme « Quitter le "
        "jeu » : la progression depuis la dernière sauvegarde est perdue. Version 1.4.3 du jeu uniquement.",
    [UI_GAME_EXIT_CLOSING] = "Fermeture du jeu...",
    [UI_MENU_QUICKSAVE] = "Sauvegarde/chargement rapide",
    [UI_MENU_QUICKSAVE_DESC] = "Une touche sauvegarde la partie immédiatement et une autre charge cette sauvegarde "
                               "(les deux lignes ci-dessous : F6 et F7 par défaut, comme dans Half-Life), sans aucun "
                               "menu à l'écran. Touches du clavier et de la souris uniquement, jeu 1.4.3 uniquement. "
                               "La sauvegarde rapide demande au jeu l'une de ses propres sauvegardes automatiques, "
                               "elle remplace donc la plus ancienne sauvegarde automatique (la sauvegarde manuelle "
                               "reste), en garde une copie comme sauvegarde rapide (le dossier quicksave du profil) "
                               "et affiche \"Partie sauvegardée\" en haut de l'image. Le chargement rapide fige "
                               "l'image sur \"Chargement de la sauvegarde rapide\" pendant qu'il parcourt hors de vue "
                               "la liste de chargement du jeu, et le jeu charge la sauvegarde rapide (environ 5 s). "
                               "Là où le jeu ne ferait pas lui-même de sauvegarde automatique (une cinématique, un "
                               "dialogue), rien n'est sauvegardé et la ligne l'indique.",
    [UI_MENU_QUICKSAVE_KEY] = "Sauvegarde rapide",
    [UI_MENU_QUICKLOAD_KEY] = "Chargement rapide",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "La touche qui lance la sauvegarde rapide ou le chargement rapide ; F6 et F7 par "
                                   "défaut, comme dans Half-Life. Sélectionnez la case et appuyez sur une touche ou "
                                   "un bouton de souris ; Suppr laisse celle-ci sans touche. Tant que la sauvegarde "
                                   "rapide est activée, les deux touches ne font rien d'autre (une note s'affiche "
                                   "quand une attribution utilise aussi la touche). totk.ini accepte tout nom de "
                                   "touche des attributions (quicksave_key, quickload_key).",
    [UI_QS_SAVED] = "Partie sauvegardée",
    [UI_QS_LOADING] = "Chargement de la sauvegarde rapide",
    [UI_QS_NOT_NOW] = "Sauvegarde rapide impossible pour le moment",
    [UI_QS_NONE] = "Aucune sauvegarde rapide pour l'instant (la touche de sauvegarde rapide en crée une)",
    [UI_QS_FAILED] = "Échec de la sauvegarde rapide : voir totk.log",
    [UI_QS_LOAD_FAILED] = "Échec du chargement rapide : voir totk.log",
    [UI_MENU_MOUSE_SENS] = "Sensibilité de la caméra à la souris",
    [UI_MENU_MOUSE_SENS_DESC] = "La vitesse à laquelle la souris tourne la caméra.",
    [UI_MENU_MOUSE_STRIP_VERTICAL] = "Souris verticale dans les listes rapides",
    [UI_MENU_MOUSE_STRIP_VERTICAL_DESC] = "En mode souris directe, le mouvement vertical envoie des pas haut et bas sur le stick droit dans les listes de la croix directionnelle (pour les mods 2D comme Material Columns). Seul l'axe dominant avance à la fois.",
    [UI_MENU_WALK_KEY] = "Touche de marche",
    [UI_MENU_WALK_KEY_DESC] = "Maintenez-la pour n'incliner qu'en partie les sticks du clavier, afin que le clavier "
                              "marche au lieu de courir. Le facteur de marche fixe de combien. La manette et la "
                              "souris ne sont pas concernées.",
    [UI_MENU_WALK_KEY_TAKEN] = "aussi %s",
    [UI_MENU_TOGGLE_ZL] = "Basculer ZL",
    [UI_MENU_TOGGLE_ZL_DESC] = "Appuyez une fois sur la touche ou le bouton de souris associé à ZL pour maintenir ZL, puis à nouveau pour relâcher. La manette reste inchangée.",
    [UI_MENU_WALK_SCALE] = "Facteur de marche",
    [UI_MENU_WALK_SCALE_DESC] = "L'inclinaison des sticks du clavier pendant que la touche de marche est maintenue. "
                                "La moitié est une marche, l'inclinaison complète une course.",
    [UI_MENU_FREECAM] = "Caméra libre",
    [UI_MENU_FREECAM_DESC] = "Permet à une combinaison ou à une touche ci-dessous de détacher la vue de Link et de la "
                             "faire voler. Désactivée par défaut : ainsi, le code de caméra du jeu s'exécute tel "
                             "quel. S'applique après un redémarrage. Versions 1.1.0 et 1.4.3 du jeu.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Activez Caméra libre ci-dessus, puis redémarrez",
    [UI_MENU_FREECAM_PAD] = "Combinaison caméra libre",
    [UI_MENU_FREECAM_PAD_DESC] = "Boutons de manette pressés ensemble qui font passer la vue par trois étapes : elle "
                                 "quitte Link et vole, elle reste là où elle a été laissée pendant que Link continue "
                                 "de jouer, puis elle revient. Pendant le vol, le jeu ne reçoit aucune entrée : le "
                                 "stick gauche fait voler le long de la vue et sur les côtés, les gâchettes vers le "
                                 "haut et le bas, le stick droit tourne, et chaque appui sur L ou R divise par deux "
                                 "ou double la vitesse. Vue fixée, Link marche là où pointe le stick gauche à "
                                 "l'écran. Versions 1.1.0 et 1.4.3 du jeu.",
    [UI_MENU_FREECAM_PAD_V143] = "Versions 1.1.0 et 1.4.3 du jeu uniquement",
    [UI_MENU_FREECAM_KEY] = "Touche de caméra libre",
    [UI_MENU_FREECAM_KEY_DESC] = "Une touche qui fait passer la vue par les mêmes étapes : elle quitte Link et vole, "
                                 "elle reste pendant que Link continue de jouer, puis elle revient. Pendant le vol : "
                                 "W A S D font voler le long de la vue et sur les côtés, les touches attribuées à ZR "
                                 "et ZL (X et Z par défaut) vers le haut et le bas, la souris et les flèches "
                                 "tournent, et les touches attribuées à L et R (Q et R) divisent par deux ou doublent "
                                 "la vitesse. Versions 1.1.0 et 1.4.3 du jeu.",
    [UI_MENU_GAME_V143_ONLY] = "Version 1.4.3 du jeu uniquement",
    [UI_SAGE_TULIN] = "Babil",
    [UI_SAGE_RIJU] = "Riju",
    [UI_SAGE_YUNOBO] = "Yunobo",
    [UI_SAGE_SIDON] = "Sidon",
    [UI_SAGE_TITLE] = "PACTE DES SAGES",
    [UI_SAGE_SUBTITLE] = "QUATRE SAGES · QUATRE SERMENTS",
    [UI_SAGE_CHOOSE] = "Choisir une direction",
    [UI_SAGE_HINT] = "CROIX DIRECTIONNELLE",
    [UI_SAGE_SELECTED] = "SÉLECTION",
    [UI_SAGE_NO_VOW] = "Serment non obtenu",
    [UI_SAGE_LOCKED] = "Verrouillé",
    [UI_SAGE_DISMISSED] = "Absent",
    [UI_SAGE_COOLDOWN] = "Recharge",
    [UI_SAGE_UNAVAILABLE] = "Indisponible",
    [UI_SAGE_READY] = "Prêt",
    [UI_SAGE_SECONDS] = "%.0f s",
    [UI_SAGE_DPAD] = "Croix directionnelle",
    [UI_SAGE_CAST] = "Activer",
    [UI_SAGE_BACK] = "Retour",
    [UI_ACH_S_SAGE_WIND] = "Sage du vent",
    [UI_ACH_S_SAGE_LIGHTNING] = "Sage de la foudre",
    [UI_ACH_S_SAGE_FIRE] = "Sage du feu",
    [UI_ACH_S_SAGE_WATER] = "Sage de l’eau",
    [UI_MENU_SAGE_COVENANT] = "Roue des sages",
    [UI_MENU_SAGE_COVENANT_DESC] = "Maintenez L, choisissez la case en haut à gauche et relâchez L. Utilisez la croix directionnelle pour activer un pouvoir ou B pour annuler. Le bouton moins ouvre la carte.",
    [UI_MENU_SAGE_PROMPT] = "Indications près des sages",
    [UI_MENU_SAGE_PROMPT_LOCKED] = "Activez la roue des Sages pour désactiver les interactions de proximité avec A.",
    [UI_MENU_SAGE_PROMPT_DESC] = "Afficher le bouton A près des sages. Les indications restent visibles en planeur et à bord des véhicules.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Ajustements de jeu",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Ajustements de jeu",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Commandes à la molette de la souris pour la rotation et la distance de "
                                             "l'Emprise, le changement d'objets et d'armes, et un zoom fluide sur la "
                                             "carte.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Rotation de l'Emprise à la molette",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Tourne directement les objets tenus par l'Emprise avec la molette de "
                                               "la souris.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Axe de rotation C de l'Emprise",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "Maintenez C en faisant défiler pour tourner les objets tenus autour "
                                               "de l'autre axe.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Sensibilité de rotation de l'Emprise",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "Vitesse à laquelle la molette de la souris tourne les objets "
                                                   "tenus.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Distance de l'Emprise à la molette",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Clic droit + molette de la souris pousse ou tire les objets tenus.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Sensibilité de distance de l'Emprise",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "Vitesse à laquelle la molette de la souris change la distance des "
                                                   "objets.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Choix d'arme à la molette",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Faites défiler la molette de la souris en exploration libre pour changer "
                                           "d'arme. Confirmez avec E.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Sensibilité de la molette des armes",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Crans de molette nécessaires pour passer à l'arme suivante.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Molette dans le menu rapide",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Faites défiler la molette de la souris pour parcourir les objets quand un "
                                         "menu de sélection rapide est ouvert.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Sensibilité de la molette du menu rapide",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Crans de molette nécessaires pour avancer d'un objet dans les menus "
                                               "de sélection rapide.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Menu rapide : navigation A / D",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Appuyez sur A / D pour aller à gauche et à droite dans les menus de sélection "
                                      "rapide.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Zoom fluide de la carte",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Zoom fluide avec inertie sur la carte de la tablette de Purah, à la molette "
                                       "de la souris.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Sensibilité du zoom de la carte",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "Vitesse à laquelle la molette de la souris zoome sur la carte.",
    [UI_MENU_STICK_SENS] = "Vitesse de la caméra au stick",
    [UI_MENU_STICK_SENS_DESC] = "Multiplie la vitesse de caméra du stick droit du jeu, vitesse maximale comprise, "
                                "pour chacune des cinq sensibilités de caméra du jeu. La souris garde son propre "
                                "réglage.",
    [UI_BINDS_HELP] = "Sélectionnez une case et appuyez sur A ou Entrée, puis sur la touche, le bouton de souris ou "
                      "le bouton de manette. Suppr ou X vide une case. Une touche déjà utilisée est déplacée ici ; un "
                      "bouton de manette s'échange avec celui qu'il remplace.",
    [UI_BINDS_COL_KEY1] = "Touche 1",
    [UI_BINDS_COL_KEY2] = "Touche 2",
    [UI_BINDS_COL_PAD] = "Manette",
    [UI_BINDS_GROUP_BUTTONS] = "Boutons",
    [UI_BINDS_GROUP_MOVE] = "Déplacement",
    [UI_BINDS_GROUP_CAMERA] = "Caméra",
    [UI_BINDS_PRESS_KEY] = "Appuyez sur une touche ou un bouton de souris pour %s",
    [UI_BINDS_PRESS_PAD] = "Appuyez sur un bouton de manette pour %s",
    [UI_BINDS_CANCEL_HINT] = "Échap annule, ou attendez %d s",
    [UI_BINDS_TAKEN] = "%s a été retiré de %s",
    [UI_BINDS_SWAPPED] = "%s échangé avec %s",
    [UI_BINDS_RESET] = "Réinitialiser tous les boutons",
    [UI_BINDS_RESET_DESC] = "Retour aux touches et boutons de manette par défaut. La disposition des boutons "
                            "ci-dessus s'applique de nouveau : les boutons de manette réattribués restent à leur "
                            "place jusqu'à cette réinitialisation.",
    [UI_BIND_A] = "A",
    [UI_BIND_B] = "B",
    [UI_BIND_X] = "X",
    [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Clic du stick gauche",
    [UI_BIND_RCLICK] = "Clic du stick droit",
    [UI_BIND_L] = "L",
    [UI_BIND_R] = "R",
    [UI_BIND_ZL] = "ZL",
    [UI_BIND_ZR] = "ZR",
    [UI_BIND_PLUS] = "Plus",
    [UI_BIND_MINUS] = "Moins",
    [UI_BIND_LEFT] = "Croix gauche",
    [UI_BIND_UP] = "Croix haut",
    [UI_BIND_RIGHT] = "Croix droite",
    [UI_BIND_DOWN] = "Croix bas",
    [UI_BIND_LSTICK_LEFT] = "Aller à gauche",
    [UI_BIND_LSTICK_UP] = "Avancer",
    [UI_BIND_LSTICK_RIGHT] = "Aller à droite",
    [UI_BIND_LSTICK_DOWN] = "Reculer",
    [UI_BIND_RSTICK_LEFT] = "Caméra à gauche",
    [UI_BIND_RSTICK_UP] = "Caméra en haut",
    [UI_BIND_RSTICK_RIGHT] = "Caméra à droite",
    [UI_BIND_RSTICK_DOWN] = "Caméra en bas",
    [UI_BIND_DESC_A] = "Interagir, ramasser, parler.",
    [UI_BIND_DESC_B] = "Courir, annuler, revenir.",
    [UI_BIND_DESC_X] = "Sauter.",
    [UI_BIND_DESC_Y] = "Attaquer.",
    [UI_BIND_DESC_LCLICK] = "S'accroupir.",
    [UI_BIND_DESC_RCLICK] = "Vue à la première personne.",
    [UI_BIND_DESC_L] = "Pouvoirs.",
    [UI_BIND_DESC_R] = "Lancer une arme.",
    [UI_BIND_DESC_ZL] = "Bouclier, cibler.",
    [UI_BIND_DESC_ZR] = "Arc.",
    [UI_BIND_DESC_PLUS] = "Menu, inventaire.",
    [UI_BIND_DESC_MINUS] = "Carte.",
    [UI_BIND_DESC_DPAD] = "Sélection rapide.",
    [UI_BIND_DESC_MOVE] = "Déplace Link comme le stick gauche. Le stick gauche de la manette fonctionne toujours "
                          "aussi.",
    [UI_BIND_DESC_CAMERA] = "Tourne la caméra comme le stick droit. La souris et le stick droit de la manette "
                            "fonctionnent toujours aussi.",
    [UI_BIND_SHAKE] = "Secouer le stick de caméra",
    [UI_BIND_DESC_SHAKE] = "Agite le stick droit à gauche et à droite pour le jeu : détache une pièce assemblée de ce "
                           "que tient l'Emprise. Maintenir la touche continue de secouer.",
    [UI_KEY_SPACE] = "Espace",
    [UI_KEY_TAB] = "Tab",
    [UI_KEY_LSHIFT] = "Maj gauche",
    [UI_KEY_LCTRL] = "Ctrl gauche",
    [UI_KEY_UP] = "Flèche haut",
    [UI_KEY_DOWN] = "Flèche bas",
    [UI_KEY_LEFT] = "Flèche gauche",
    [UI_KEY_RIGHT] = "Flèche droite",
    [UI_KEY_MOUSE_L] = "Clic gauche",
    [UI_KEY_MOUSE_R] = "Clic droit",
    [UI_KEY_MOUSE_M] = "Clic milieu",
    [UI_KEY_MOUSE_X1] = "Souris 4",
    [UI_KEY_MOUSE_X2] = "Souris 5",
    [UI_KEY_ENTER] = "Entrée",
    [UI_KEY_BACKSPACE] = "Retour arrière",
    [UI_KEY_RSHIFT] = "Maj droite",
    [UI_KEY_RCTRL] = "Ctrl droite",
    [UI_KEY_LALT] = "Alt",
    [UI_KEY_CAPSLOCK] = "Verr. Maj",
    [UI_KEY_INSERT] = "Inser",
    [UI_KEY_DELETE] = "Suppr",
    [UI_KEY_HOME] = "Début",
    [UI_KEY_END] = "Fin",
    [UI_KEY_PAGEUP] = "Page préc.",
    [UI_KEY_PAGEDOWN] = "Page suiv.",
    [UI_KEY_NUM_FMT] = "Pavé num. %s",
    [UI_PAD_SOUTH] = "Bouton du bas",
    [UI_PAD_EAST] = "Bouton de droite",
    [UI_PAD_WEST] = "Bouton de gauche",
    [UI_PAD_NORTH] = "Bouton du haut",
    [UI_PAD_LSTICK] = "Stick gauche",
    [UI_PAD_RSTICK] = "Stick droit",
    [UI_PAD_L] = "Bouton de tranche gauche",
    [UI_PAD_R] = "Bouton de tranche droit",
    [UI_PAD_START] = "Start",
    [UI_PAD_BACK] = "Retour",
    [UI_PAD_DPAD_LEFT] = "Croix gauche",
    [UI_PAD_DPAD_UP] = "Croix haut",
    [UI_PAD_DPAD_RIGHT] = "Croix droite",
    [UI_PAD_DPAD_DOWN] = "Croix bas",
    [UI_PAD_ZL] = "Gâchette gauche",
    [UI_PAD_ZR] = "Gâchette droite",
    [UI_PAD_LPADDLE1] = "Palette arrière gauche",
    [UI_PAD_RPADDLE1] = "Palette arrière droite",
    [UI_PAD_LPADDLE2] = "Palette arrière gauche 2",
    [UI_PAD_RPADDLE2] = "Palette arrière droite 2",
    [UI_PAD_TOUCHPAD] = "Clic du pavé tactile",
    [UI_PAD_CROSS] = "Croix",
    [UI_PAD_CIRCLE] = "Rond",
    [UI_PAD_SQUARE] = "Carré",
    [UI_PAD_TRIANGLE] = "Triangle",
    [UI_MENU_AMIIBO_DIR] = "Dossier des amiibo",
    [UI_MENU_AMIIBO_OPEN] = "Ouvrir",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Dossier par défaut",
    [UI_MENU_AMIIBO_REFRESH] = "Actualiser",
    [UI_MENU_AMIIBO_PICK] = "Dumps d'amiibo (fichiers .bin ou .nfc de 540 octets) :",
    [UI_MENU_AMIIBO_NO_DIR] = "Impossible d'ouvrir le dossier %s",
    [UI_MENU_AMIIBO_READER] = "Lecteur NFC",
    [UI_MENU_AMIIBO_STATE] = "Lecteur :",
    [UI_MENU_AMIIBO_STATE_IDLE] = "prêt",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "le jeu attend un amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "amiibo sur le lecteur",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "le jeu lit l'amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "désactivé",
    [UI_MENU_AMIIBO_FILE] = "Fichier choisi :",
    [UI_MENU_AMIIBO_NO_FILE] = "(aucun fichier choisi)",
    [UI_MENU_AMIIBO_TAP] = "Poser l'amiibo",
    [UI_MENU_AMIIBO_REMOVE] = "Retirer l'amiibo",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Retirer l'amiibo tout seul après l'avoir posé",
    [UI_MENU_AMIIBO_HOLD] = "Temps sur le lecteur",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo sur le lecteur :",
    [UI_MENU_AMIIBO_NO_TAG] = "Aucun amiibo sur le lecteur.",
    [UI_MENU_AMIIBO_TAG_FILE] = "Fichier : %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Personnage %s, série %02x, numéro %04x, type %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID : %s",
    [UI_MENU_AMIIBO_READY] = "Prêt",
    [UI_MENU_AMIIBO_TAPPED] = "Posé : %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "Pas un dump d'amiibo (NTAG215 de 540 octets) : %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo retiré",
    [UI_MENU_AMIIBO_STATUS] = "État : %s",
    [UI_MENU_MENU_LANG] = "Langue du menu",
    [UI_MENU_MENU_LANG_DESC] = "Langue de ce menu et de l'affichage des performances.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatique (selon Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Affiche \"Joue à TotK Recomp\" avec le temps de jeu dans votre statut Discord "
                                 "pendant que le jeu tourne. discord_app_id et discord_image dans totk.ini "
                                 "choisissent l'application.",
    [UI_MENU_GROUP_COMPANION] = "Applications compagnons", [UI_MENU_CONTROL] = "Connexion pour applis de carte",
    [UI_MENU_CONTROL_DESC] = "Permet à une carte ou à une autre application de ce PC de suivre Link : elle peut lire où il est "
                             "et dans quelle direction il regarde. Seuls les programmes de ce PC peuvent se connecter, et ils "
                             "ne peuvent rien changer dans le jeu. Autre port : control dans totk.ini.",
    [UI_MENU_CONTROL_ON] = "Activé, port %s", [UI_MENU_CONTROL_LISTENING] = "en écoute",
    [UI_MENU_CONTROL_BUSY] = "port déjà utilisé",
    [UI_MENU_ADV_WARNING] = "Ces paramètres servent aux tests et au dépannage. Ne les modifiez que si vous savez "
                            "pourquoi.",
    [UI_MENU_GROUP_SCHED] = "Ordonnancement",
    [UI_MENU_GROUP_SHADERS] = "Shaders et pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Textures et mémoire",
    [UI_MENU_GROUP_FIXES] = "Corrections du rendu",
    [UI_MENU_GROUP_VULKAN] = "Vulkan",
    [UI_MENU_GROUP_DIAG] = "Diagnostic",
    [UI_MENU_ASYNC_PREEMPT] = "Préemption des cœurs virtuels",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Permet à un thread du jeu d'en interrompre un autre sur le même cœur virtuel.",
    [UI_MENU_PREEMPT_OFF] = "Désactivée",
    [UI_MENU_PREEMPT_ON] = "Activée",
    [UI_MENU_PREEMPT_INHERIT] = "Héritage seulement",
    [UI_MENU_REPLAY_ASYNC] = "Préparation GPU des images sur son propre thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Prépare les images pour le GPU sur un thread séparé au lieu du thread du jeu. "
                                  "Ajoute jusqu'à une image de latence.",
    [UI_MENU_REPLAY_WORKERS] = "Threads de préparation GPU",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Enregistre les grandes images pour le GPU sur plusieurs threads à la fois. Utile "
                                    "quand le CPU limite la fréquence d'images ; demande au moins 8 processeurs "
                                    "logiques. Désactivé enregistre sur un seul thread.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "actuel : %s",
    [UI_MENU_TIMER_1MS] = "Minuteur Windows de 1 ms",
    [UI_MENU_TIMER_1MS_DESC] = "Porte la résolution du minuteur système à 1 ms pour un rythme d'images plus régulier.",
    [UI_MENU_SYNC_AHEAD] = "Une image d'avance sur le GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "Le jeu prépare l'image suivante pendant que la carte graphique dessine encore la précédente. Plus d'images par seconde, une image de latence d'entrée en plus.",
    [UI_MENU_HOST_CHECKPOINT] = "Cession rapide du cœur",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "Un thread du jeu cède son cœur virtuel à un thread plus important dès qu'il quitte le code du portage, et non à son prochain appel système.",
    [UI_MENU_PIPE_WAIT] = "Gestion des draws en attente",
    [UI_MENU_PIPE_WAIT_DESC] = "Par défaut garde l'ordonnancement actuel avec un worker réservé aux draws en attente "
                               "; Ancien (draw) utilise l'ordonnancement précédent.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Par défaut",
    [UI_MENU_PIPE_WAIT_DRAW] = "Ancien (draw)",
    [UI_MENU_PIPE_SKIP] = "Draws ignorés pendant la création d'un pipeline",
    [UI_MENU_PIPE_SKIP_DESC] = "Quels draws sont abandonnés au lieu d'attendre leur pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Strict",
    [UI_MENU_PIPE_SKIP_ANY] = "Tous",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Passes plein écran",
    [UI_MENU_LIB_PREBUILD] = "Préconstruction des bibliothèques d'étapes",
    [UI_MENU_LIB_PREBUILD_DESC] = "Construit à l'avance les bibliothèques d'étapes de shaders en arrière-plan.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Threads de préconstruction des bibliothèques",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Threads utilisés pour la préconstruction ; Automatique choisit un nombre "
                                          "selon votre CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Préconstruction des pipelines",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Construit à l'avance les pipelines connus.",
    [UI_MENU_PREWARM_XLATE] = "Préchauffage du traducteur",
    [UI_MENU_PREWARM_XLATE_DESC] = "Threads qui traduisent les shaders connus au démarrage ; Automatique prend la "
                                   "moitié des threads du CPU, 16 au plus.",
    [UI_MENU_GPL] = "Bibliothèque de pipelines graphiques",
    [UI_MENU_GPL_DESC] = "Utilise l'extension Vulkan de bibliothèque de pipelines ; désactivez-la si votre pilote "
                         "fonctionne mal avec.",
    [UI_MENU_ASTC] = "Décodage des textures ASTC",
    [UI_MENU_ASTC_DESC] = "Où les textures compressées ASTC sont décodées.",
    [UI_MENU_ASTC_AUTO] = "Automatique",
    [UI_MENU_ASTC_GPU] = "Shader GPU",
    [UI_MENU_ASTC_NATIVE] = "Natif",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "Mode mémoire GPU",
    [UI_MENU_MEMORY_DESC] = "Comment la mémoire du jeu est partagée avec le GPU.",
    [UI_MENU_MEMORY_AUTO] = "Automatique",
    [UI_MENU_MEMORY_IMPORT] = "Importation",
    [UI_MENU_MEMORY_MIRROR] = "Miroir",
    [UI_MENU_MEMORY_VERIFY] = "Vérification",
    [UI_MENU_TEX_ALIAS] = "Alias de textures",
    [UI_MENU_TEX_ALIAS_DESC] = "Une nouvelle texture créée sur la mémoire d'une texture active commence avec son "
                               "contenu au lieu d'être vide.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Limite de mémoire des textures",
    [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Pourcentage de mémoire vidéo au-delà duquel les textures libérées par le jeu "
                                       "sont abandonnées (elles reviennent du stockage quand elles resservent). 0 les "
                                       "garde.",
    [UI_MENU_ASTC_BC] = "Compresser l'ASTC en BC3",
    [UI_MENU_ASTC_BC_DESC] = "Avec le décodeur GPU : réencode les textures ASTC décodées en BC3, un quart de la "
                             "mémoire vidéo. Pour les GPU de 4 Go ou moins ; les textures paraissent un peu plus "
                             "pixelisées.",
    [UI_MENU_LOD_GUARD] = "Protection LOD",
    [UI_MENU_LOD_GUARD_DESC] = "Évite que des objets clignotent au mauvais endroit ou que le lointain paraisse plat "
                               "pendant une image, en attendant que le jeu ait fini de réécrire les données de niveau "
                               "de détail avant que le GPU les lise.",
    [UI_MENU_FIX_C0] = "Correction du tampon de constantes",
    [UI_MENU_FIX_C0_DESC] = "Remplit la banque de constantes c0 réservée au pilote (tailles de stockage, taille de "
                            "dispatch, taille de point, instance de base) au lieu de lire des zéros.",
    [UI_MENU_FIX_ZERO] = "Remettre à zéro la nouvelle mémoire GPU",
    [UI_MENU_FIX_ZERO_DESC] = "Les nouveaux pools de mémoire GPU commencent remplis de zéros, comme la mémoire de la "
                              "Switch.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Particules après DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "Avec DLAA, la poussière et les autres particules sont dessinées par-dessus "
                                        "l'image déjà lissée par DLSS, comme le jeu les dessine sans DLSS : les "
                                        "petites particules dans le brouillard (sanctuaires) ne disparaissent plus et "
                                        "ne laissent plus de traînées. Le brouillard et les nuages passent toujours "
                                        "par DLSS, donc les bords lointains sur le ciel restent nets. Désactivé : "
                                        "DLSS traite aussi les particules, comme avant. Mode DLAA uniquement ; les "
                                        "modes DLSS avec mise à l'échelle les traitent toujours. S'applique "
                                        "immédiatement.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Exposition DLSS fixe",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS prend la luminosité de l'image du jeu telle quelle au lieu d'estimer "
                                         "l'exposition à chaque image : dans les scènes sombres (les Profondeurs), "
                                         "les grandes zones de brouillard ne s'assombrissent ni ne s'éclaircissent "
                                         "plus pendant une image quand la caméra bouge. Désactivé : DLSS estime "
                                         "lui-même l'exposition, comme avant. S'applique immédiatement.",
    [UI_MENU_BIND_SKIP] = "Ignorer les liaisons répétées",
    [UI_MENU_BIND_SKIP_DESC] = "Optimisation : ignore les liaisons qui n'ont pas changé.",
    [UI_MENU_SHADER_MEMO] = "Mémo des shaders",
    [UI_MENU_SHADER_MEMO_DESC] = "Optimisation : mémorise les recherches de shaders.",
    [UI_MENU_PIPE_MEMO] = "Mémo des pipelines",
    [UI_MENU_PIPE_MEMO_DESC] = "Optimisation : réutilise le pipeline du draw précédent quand son état se répète.",
    [UI_MENU_TEX_MEMO] = "Mémo des liaisons de textures",
    [UI_MENU_TEX_MEMO_DESC] = "Optimisation : mémorise les descripteurs de textures entre les draws.",
    [UI_MENU_DESC_TEMPLATE] = "Modèles de descripteurs",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Optimisation : met à jour les descripteurs en bloc.",
    [UI_MENU_PUSH_SKIP] = "Ignorer les push constants répétées",
    [UI_MENU_PUSH_SKIP_DESC] = "Optimisation : ignore les push constants qui n'ont pas changé.",
    [UI_MENU_SPLIT_DRAWS] = "Envoi anticipé au GPU",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Envoie le travail GPU par parties tous les N draws entre les passes pour que le GPU "
                                 "commence plus tôt ; 0 le désactive.",
    [UI_MENU_VK_VALIDATION] = "Couche de validation",
    [UI_MENU_VK_VALIDATION_DESC] = "Vérifie chaque appel Vulkan et ralentit beaucoup le jeu.",
    [UI_MENU_VK_VALIDATION_MISSING] = "La couche de validation n'est pas installée.",
    [UI_MENU_VK_DYN_VERTEX] = "État de sommets dynamique",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Force l'entrée de sommets dynamique en activé ou désactivé ; la valeur par défaut "
                                   "dépend du GPU.",
    [UI_MENU_VK_DYN_A2C] = "Alpha to coverage dynamique",
    [UI_MENU_VK_DYN_A2C_DESC] = "Force l'alpha to coverage dynamique en activé ou désactivé. Par défaut : désactivé "
                                "avec le pilote AMD pour RDNA 2 et antérieurs, qui dessine alors les personnages en "
                                "noir, activé ailleurs.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Fixer la taille des sous-groupes",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Fixe la taille des sous-groupes des shaders.",
    [UI_MENU_TRACE] = "Journal des performances",
    [UI_MENU_TRACE_DESC] = "Écrit les temps d'image dans un fichier.",
    [UI_MENU_FLIGHT] = "Enregistreur de vol",
    [UI_MENU_FLIGHT_DESC] = "Garde un court historique et l'enregistre quand une image se fige.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Seuil de blocage (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Temps d'image compté comme un blocage.",
    [UI_MENU_PASS_CRUMBS] = "Marques de passes GPU",
    [UI_MENU_PASS_CRUMBS_DESC] = "Après un plantage du GPU, le journal nomme la passe de rendu en cours. Automatique "
                                 ": AMD uniquement. Activé : aussi NVIDIA, pour un faible coût.",
    [UI_MENU_INPUT_RECORD] = "Enregistrement des entrées",
    [UI_MENU_INPUT_RECORD_DESC] = "Écrit vos entrées dans un fichier pour les rapports de bug.",
    [UI_MENU_OPEN_LOG] = "Ouvrir le dossier des journaux",
    [UI_MENU_OPEN_LOG_DESC] = "Affiche le dossier contenant les fichiers journaux.",
    [UI_MENU_COPY_INFO] = "Copier les infos système",
    [UI_MENU_COPY_INFO_DESC] = "Copie le GPU, le pilote, le CPU, la RAM et les paramètres modifiés dans le "
                               "presse-papiers.",
    [UI_MENU_COPY_INFO_DONE] = "Copié",
    [UI_MENU_ACTION_FAILED] = "n'a pas fonctionné",
    [UI_MENU_RESET] = "Rétablir tous les paramètres par défaut",
    [UI_MENU_RESET_DESC] = "S'applique à tous les onglets.",
    [UI_MENU_RESET_CONFIRM] = "Rétablir chaque paramètre à sa valeur par défaut ?",
    [UI_MENU_RESET_YES] = "Rétablir",
    [UI_MENU_RESET_NO] = "Annuler",
    [UI_MENU_OV_FPS] = "%.0f IPS",
    [UI_MENU_OV_FRAME_MS] = "%.1f ms",
    [UI_MENU_OV_GAME_PCT] = "jeu %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "IPS",
    [UI_MENU_OV_FRAME_LABEL] = "Image",
    [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% min %.0f",
    [UI_MENU_OV_LOW01] = "0,1%% min %.0f",
    [UI_MENU_OV_GPU] = "GPU",
    [UI_MENU_OV_CPU] = "CPU",
    [UI_MENU_OV_RAM] = "RAM",
    [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Température",
    [UI_MENU_OV_POWER] = "Puissance",
    [UI_MENU_OV_CLOCK] = "Fréquence",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "Préparation GPU des images",
    [UI_MENU_OV_GPU_TIME] = "GPU occupé par image",
    [UI_MENU_OV_PIPE_WAIT] = "Attentes de pipelines",
    [UI_MENU_OV_SHADER_WAIT] = "Attentes de shaders",
    [UI_MENU_OV_TEX_UPLOADS] = "Envois de textures",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%",
    [UI_MENU_OV_FMT_TEMP] = "%.0f °C",
    [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz",
    [UI_MENU_OV_FMT_GB] = "%.1f Go",
    [UI_MENU_OV_FMT_GB_OF] = "/ %.1f Go",
    [UI_MENU_OV_GAME_GB] = "jeu %.1f Go",
    [UI_MENU_OV_FMT_MS] = "%.2f ms",
    [UI_MENU_OV_PER_FRAME] = "%.1f par image",
    [UI_MENU_OV_WINDOW] = "Fenêtre",
    [UI_MENU_OV_OUTPUT] = "Image du jeu",
    [UI_MENU_OV_SCENE] = "Scène 3D",
    [UI_MENU_OV_UPSCALER] = "Upscaler 3D",
    [UI_MENU_OV_SCALING] = "Mise à l'échelle",
    [UI_MENU_OV_LIMIT] = "Limite d'images",
    [UI_MENU_OV_PRESENT] = "Présentation",
    [UI_MENU_OV_SHOWN] = "Affichées",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, netteté %d%%",
    [UI_MENU_OV_SCALE_NONE] = "aucune (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilinéaire",
    [UI_MENU_OV_SCALE_DOWN] = "bilinéaire (FSR ne fait qu'agrandir)",
    [UI_MENU_TAB_CHEATS] = "Triches",
    [UI_MENU_CHEATS_NONE] = "Aucun code de triche pour cette version du jeu. Les codes d'un mod sont un fichier de "
                            "triche Atmosphère dans son dossier cheats, nommé d'après le build du jeu : "
                            "mods\\<mod>\\cheats\\%s. Redémarrez le jeu pour les lire. Pour les codes qui modifient "
                            "le code du jeu, le jeu se reconstruit au démarrage (quelques minutes).",
    [UI_MENU_CHEATS_MOD] = "%s : %d codes",
    [UI_MENU_CHEAT_CODE_DESC] = "Modifie le code du jeu. Bascule immédiatement.",
    [UI_MENU_CHEAT_KEY_DESC] = "Modifie le code du jeu tant que vous maintenez %s. Bascule immédiatement.",
    [UI_MENU_CHEAT_DATA_DESC] = "Écrit dans la mémoire du jeu à chaque image tant qu'il est activé.",
    [UI_MENU_CHEAT_MASTER] = "toujours activé",
    [UI_MENU_CHEAT_MASTER_DESC] = "Le code maître du fichier : il est toujours activé.",
    [UI_MENU_CHEAT_RESTORE] = "inutile",
    [UI_MENU_CHEAT_RESTORE_DESC] = "Il ne fait que réécrire le code d'origine du jeu. Désactiver un code le fait déjà.",
    [UI_MENU_CHEAT_REBUILD] = "après la reconstruction",
    [UI_MENU_CHEAT_REBUILD_DESC] = "Ce code modifie le code du jeu et est nouveau ou modifié depuis la construction "
                                   "du jeu. Le jeu l'intègre à son prochain démarrage (quelques minutes), ou utilisez "
                                   "Reconstruire le jeu maintenant.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "non pris en charge",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "Ce code ne peut pas être utilisé avec cette version du jeu :",
    [UI_MENU_CHEATS_REBUILD] = "Reconstruire le jeu maintenant",
    [UI_MENU_CHEATS_REBUILD_DESC] = "Certains codes modifient le code du jeu et n'y sont pas intégrés : ils sont "
                                    "nouveaux ou modifiés, ou leur dernière reconstruction a échoué ou a été annulée. "
                                    "Ferme le jeu ; l'installation les intègre (quelques minutes) et relance le jeu. "
                                    "La progression depuis votre dernière sauvegarde est perdue.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "Ce mod modifie le code du jeu (exefs) d'une façon que le portage ne peut pas "
                                       "appliquer, donc tout le mod reste désactivé. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Ses correctifs de code (exefs) sont faits pour une autre version du jeu.",
    [UI_MENU_MODS_EXEFS_ON] = "Correctifs de code utilisés : %d fichiers.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Correctifs de code utilisés : %d fichiers. Ils remplacent le correctif %s du "
                                      "portage, qui reste désactivé tant que ce mod est activé.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Son propre code de jeu (%s) n'est pas chargé : le reste du mod est utilisé. "
                                  "Désactivez le mod si le jeu se comporte mal avec.",
    [UI_MENU_MODS_PLUGIN_ON] = "Son plugin est actif : %d hooks dans le code du jeu.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Son plugin %s ne peut pas fonctionner dans le portage : %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "Tout le mod reste désactivé. Son interrupteur \"Utiliser ... sans son code\" "
                                      "ci-dessous en utilise le reste.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Son plugin reste désactivé cette fois : il a démarré autrement que lors de la "
                                "construction (%s). Le jeu le reconstruit au prochain démarrage.",
    [UI_MENU_MODS_WITHOUT_CODE] = "Utiliser %s sans son code",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "Le mod ci-dessus apporte du code que le portage ne peut pas exécuter : son "
                                       "propre code de jeu (un plugin subsdk ou un main remplacé) ou des correctifs "
                                       "de code (exefs) que le portage ne peut pas appliquer. Désactivé : tout le mod "
                                       "reste désactivé. Activé : ce code est laissé de côté et le reste du mod est "
                                       "utilisé : ses fichiers RomFS, ses codes de triche et les correctifs de code "
                                       "qui fonctionnent. Ses fichiers peuvent avoir besoin du code manquant ; "
                                       "désactivez-le de nouveau si le jeu se comporte mal. S'applique au prochain "
                                       "démarrage.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "Activé pour tous les mods : mods_without_code = 1 dans totk.ini.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u de ses fichiers de correctifs de code (exefs) ne peuvent pas être appliqués et "
                                   "sont laissés de côté : le reste du mod est utilisé. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u de ses fichiers remplacent ceux de %s, placé plus bas dans la liste.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u octets de ses modifications des données du jeu viennent de %s, placé plus "
                                     "haut dans la liste.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u octets de ses modifications des données du jeu remplacent ceux de %s, placé "
                                    "plus bas dans la liste.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u de ses emplacements de correctifs de code sont remplacés par ceux de %s, "
                                     "placé plus haut dans la liste.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "Il remplace %u emplacements de correctifs de code de %s, placé plus bas dans la "
                                    "liste.",
    // The loading window (loadwin_win.c)
    [UI_LW_STAGE_START] = "Préparation",
    [UI_LW_STAGE_GPU] = "Démarrage du rendu graphique",
    [UI_LW_STAGE_FILES] = "Préparation des fichiers du jeu",
    [UI_LW_STAGE_SHADERS] = "Chargement des shaders",
    [UI_LW_STAGE_PIPELINES] = "Création des pipelines",
    [UI_LW_STAGE_GAME] = "Démarrage du jeu",
    [UI_LW_FAILED] = "Le jeu s'est arrêté",
    [UI_LW_FAILED_HINT] = "Le journal ci-dessous en donne la raison. Copiez-le pour un rapport de bug, puis fermez cette "
                          "fenêtre.",
    [UI_LW_VERSION] = "v%s · jeu %s",
    [UI_LW_COUNT] = "%s sur %s",
    [UI_LW_LEFT_ITEMS] = "encore %s",
    [UI_LW_LEFT_SEC] = "encore environ %d s",
    [UI_LW_LEFT_MIN] = "encore environ %d min",
    [UI_LW_LEFT_FEW] = "encore quelques secondes",
    [UI_LW_ALSO] = "Aussi : %s",
    [UI_LW_GAME_SEC] = "Le jeu démarre dans environ %d s",
    [UI_LW_GAME_MIN] = "Le jeu démarre dans environ %d min",
    [UI_LW_GAME_SOON] = "Le jeu démarre d'un instant à l'autre",
    [UI_LW_ELAPSED] = "Écoulé %d:%02d",
    [UI_LW_DETAILS] = "Détails",
    [UI_LW_HIDE] = "Masquer les détails",
    [UI_LW_COPY] = "Copier le journal",
    [UI_LW_COPIED] = "Copié",
    [UI_LW_CLOSE] = "Fermer et quitter le jeu",
    [UI_LW_THOUSANDS] = " ",
    [UI_MENU_GROUP_WINDOW] = "Fenêtre et écran",
    [UI_MENU_GROUP_FRAMERATE] = "Fréquence d’images",
    [UI_MENU_GROUP_CAMERA] = "Caméra",
    [UI_MENU_GROUP_WORLD] = "Qualité du monde et ombres",
    [UI_MENU_MONITOR_HINT] = "Votre écran : %d × %d",
    [UI_MENU_REFRESH_HINT] = "Votre écran fonctionne à %.0f Hz. Les limites divisant cette valeur sont les plus fluides (ou toute valeur avec FreeSync / G-Sync).",
    [UI_MENU_RENDER_SIZE_HINT] = "Taille actuelle du rendu 3D : %u × %u.",
    [UI_MENU_GROUP_SYSTEM] = "Langue et système",
    [UI_MENU_GROUP_PORT_FEATURES] = "Fonctions du port",
    [UI_MENU_GROUP_PROFILES_UPDATES] = "Profils et mises à jour",
    [UI_MENU_GROUP_GAMEPAD] = "Manette",
    [UI_MENU_GROUP_KBM] = "Clavier et souris",
    [UI_MENU_GROUP_HIGHFPS] = "Correctifs haute fréquence",
    [UI_MENU_SEARCH_HINT] = "Rechercher options, mods, codes...",
    [UI_MENU_SEARCH_ALL] = "Partout",
    [UI_MENU_SEARCH_TAB] = "Section",
    [UI_MENU_SEARCH_NONE] = "Aucun paramètre correspondant.",
    [UI_MENU_SEARCH_AMIIBO_JUMP] = "Ouvrir la section Amiibo",
    [UI_MENU_RESET_TAB] = "Réinitialiser la section",
    [UI_MENU_RESET_TAB_CONFIRM] = "Réinitialiser tous les paramètres de cette section ?",
    [UI_CONFIG_PLAY] = "Jouer",
    [UI_CONFIG_CLOSE] = "Fermer",
    [UI_CONFIG_RETRY] = "Réessayer",
    [UI_CONFIG_DISCARD] = "Annuler les modifications",
    [UI_MENU_MODS_TKMM_TIP] = "Astuce : TKMM est recommandé pour fusionner des mods RomFS en conflit.",
    [UI_MENU_MODS_TKMM_CONFLICT] = "Conflits RomFS détectés (%d paires). Le mod supérieur l’emporte. Utilisez TKMM pour fusionner proprement.",
    [UI_MENU_MODS_ADD_ZIP] = "+ Depuis .zip",
    [UI_MENU_MODS_ADD_FOLDER] = "+ Dossier",
    [UI_MENU_MODS_REFRESH] = "Actualiser",
    [UI_MENU_MODS_DELETE] = "Supprimer",
    [UI_MENU_MODS_DELETE_CONFIRM] = "Supprimer le mod « %s » du dossier mods ?",
    [UI_MENU_MODS_OVERWRITE_CONFIRM] = "Remplacer les dossiers de mod existants : %s ?",
    [UI_MENU_MODS_INSTALLING] = "Installation du mod...",
    [UI_MENU_MODS_INSTALL_OK] = "%d mod(s) installé(s).",
    [UI_MENU_MODS_INSTALL_RESTART] = "%d mod(s) installé(s). Redémarrez pour appliquer.",
    [UI_MENU_MODS_ERR_ARCHIVE] = "Format d’archive non pris en charge. Extrayez ou recompressez en .zip.",
    [UI_MENU_MODS_ERR_TKMM] = "Cela ressemble à un paquet TKMM/BCML. Fusionnez-le d’abord via TKMM.",
    [UI_MENU_MODS_ERR_EMPTY] = "Aucun dossier de mod (romfs, exefs ou cheats) trouvé.",
    [UI_MENU_MODS_ERR_UNSAFE] = "L’archive contient des chemins dangereux ou dépasse les limites.",
    [UI_MENU_MODS_ERR_FAILED] = "Échec de l’installation du mod.",
    [UI_MENU_MODS_MOVE_LOCKED] = "Réorganisation désactivée pendant la recherche.",
    [UI_MENU_SEARCH_TITLE] = "Rechercher",
    [UI_MENU_OSK_SPACE] = "Espace",
    [UI_MENU_OSK_DELETE] = "Effacer",
    [UI_MENU_OSK_CLEAR] = "Vider",
    [UI_MENU_OSK_CANCEL] = "Annuler",
    [UI_MENU_OSK_OK] = "OK",
    [UI_MENU_OSK_HINT] = "%s : saisir   %s : effacer   %s : OK",
    [UI_MENU_PAD_HINT] = "%s/%s : Section   %s : Rechercher   %s : Tout/Section",
    [UI_MENU_CHEATS_ADD_TXT] = "+ Charger .txt",
    [UI_MENU_CHEATS_INSTALL_OK] = "Code ajouté dans mods/%s. Redémarrez pour appliquer.",
    [UI_MENU_MODS_ADD] = "+ Ajouter un mod",
    [UI_MENU_MODS_GAMEBANANA] = "GameBanana",
    [UI_MENU_MODS_GAMEBANANA_DESC] = "Parcourir les mods Tears of the Kingdom sur GameBanana (navigateur).",
    [UI_MENU_MODS_TKMM] = "TKMM",
    [UI_MENU_MODS_TKMM_DESC] = "Tears of the Kingdom Mod Manager pour fusionner les mods RomFS (navigateur).",
    [UI_MENU_GROUP_MODS_ADV] = "Mods et code",
    [UI_MENU_MODS_REBUILD] = "Reconstruction auto des mods",
    [UI_MENU_MODS_REBUILD_DESC] = "Ouvrir automatiquement la reconstruction quand des mods ou codes changent.",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL] = "Désactiver le code des mods",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC] = "Ignorer les patchs ExeFS et plugins de tous les mods (RomFS uniquement).",
    [UI_MENU_TEX_HEAP_EXTRA] = "Mémoire de textures extra",
    [UI_MENU_TEX_HEAP_EXTRA_DESC] = "Mémoire supplémentaire pour les packs de textures HD (MiB).",
    [UI_MENU_AUDIO_PREFILL] = "Tampon audio",
    [UI_MENU_AUDIO_PREFILL_DESC] = "Pré-remplissage audio initial en millisecondes.",
    [UI_MENU_PAD_BACKGROUND] = "Manette en arrière-plan",
    [UI_MENU_PAD_BACKGROUND_DESC] = "Lire la manette même sans focus fenêtre. Désactivé sous Steam en auto.",
    [UI_MENU_PCORE] = "Préférer les cœurs P",
    [UI_MENU_PCORE_DESC] = "Garder les threads principaux sur les cœurs rapides (CPU hybrides).",
    [UI_MENU_CONSOLE] = "Afficher la console",
    [UI_MENU_CONSOLE_DESC] = "Afficher la console de log sous Windows au lieu de la fenêtre de chargement.",
    [UI_MENU_ADDR_REPORT] = "Carte GPU en cas de crash",
    [UI_MENU_ADDR_REPORT_DESC] = "Suivre les adresses GPU pour diagnostiquer les erreurs device lost (-4).",
    [UI_LW_REPORT] = "Enregistrer rapport (.zip)",
    [UI_LW_REPORT_SAVED] = "Rapport enregistré",
    [UI_LW_OLD_ADRENO_DRIVER] = "Le pilote graphique de ce PC Snapdragon est trop ancien : l'image peut être incorrecte et l'écran peut se figer. Installez le pilote graphique Qualcomm 31.0.121.0 ou plus récent.\n\nPour masquer ce message, réglez adreno_driver_warning = 0 dans totk.ini.",
    [UI_MENU_BUG_REPORT] = "Enregistrer rapport (.zip)",
    [UI_MENU_BUG_REPORT_DESC] = "Regroupe le journal, totk.ini, la version, le matériel et les mods dans logs/ sans sauvegardes ni clés.",
    [UI_MENU_BUG_REPORT_DONE] = "Enregistré",
    [UI_CRASH_MODS_NOTE] = "(%d mod(s) activé(s) — essayez de les désactiver dans totk-config → Mods.)",
    [UI_CRASH_DEVICE_LOST_HEAD] = "Périphérique GPU perdu (-4)",
    [UI_CRASH_DEVICE_LOST_ADVICE] = "Mettez à jour le pilote GPU, fermez OBS (ou capture de fenêtre) et désactivez overlays et overclocking.",
    [UI_CRASH_VRAM_OOM_HEAD] = "Mémoire vidéo insuffisante (-2)",
    [UI_CRASH_VRAM_OOM_ADVICE] = "Activez « Compresser ASTC en BC3 » (astc_bc = 1) dans totk-config → Avancé, réduisez la résolution/ombres et les packs de textures.",
    [UI_CRASH_RAM_OOM_HEAD] = "Mémoire insuffisante",
    [UI_CRASH_RAM_OOM_ADVICE] = "Fermez d'autres programmes et réglez le fichier d'échange Windows sur Automatique ou 16 Go+.",
    [UI_CRASH_GPU_DRIVER_HEAD] = "Plantage du pilote GPU",
    [UI_CRASH_GPU_DRIVER_ADVICE] = "Mettez à jour le pilote GPU, supprimez shader-cache et pipeline-cache et désactivez les overlays Vulkan.",
    [UI_CRASH_NO_VULKAN_HEAD] = "Erreur d'initialisation graphique",
    [UI_CRASH_NO_VULKAN_ADVICE] = "Aucun périphérique Vulkan 1.3 utilisable. Mettez à jour le pilote et vérifiez le GPU dans totk-config → Écran.",
    [UI_CRASH_GAME_FILES_HEAD] = "Fichiers du jeu manquants ou corrompus",
    [UI_CRASH_GAME_FILES_ADVICE] = "Reconstruisez le jeu avec TotK-Setup à partir d'un dump propre.",
    [UI_CRASH_MODS_HEAD] = "Erreur de mod ou plugin",
    [UI_CRASH_MODS_ADVICE] = "Vérifiez totk-config → Mods et fusionnez les mods RomFS en conflit avec TKMM.",
    [UI_CRASH_PROFILE_BUSY_HEAD] = "Profil déjà utilisé",
    [UI_CRASH_PROFILE_BUSY_ADVICE] = "Fermez l'autre fenêtre totk.exe ou choisissez un autre profil.",
    [UI_CRASH_SAVE_ACCESS_HEAD] = "Impossible d'écrire les sauvegardes",
    [UI_CRASH_SAVE_ACCESS_ADVICE] = "Vérifiez l'espace disque, sortez le jeu de OneDrive/Program Files et excluez-le de l'antivirus.",
    [UI_CRASH_CPU_HEAD] = "Instructions CPU non prises en charge",
    [UI_CRASH_CPU_ADVICE] = "Reconstruisez le jeu avec TotK-Setup sur ce PC.",
    [UI_CRASH_INTERNAL_HEAD] = "TotK Recomp s'est arrêté",
    [UI_CRASH_INTERNAL_ADVICE] = "Vos sauvegardes sont intactes. Cliquez sur « Enregistrer rapport (.zip) » pour créer un issue GitHub.",
