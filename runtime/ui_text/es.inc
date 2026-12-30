// Spanish UI strings included into text_es[] in runtime/ui_text.c.
    SWKBD("Introducir texto", "Introduce un nombre", "Caballo", "Aceptar", "Cancelar", "Mando: A = Aceptar, B = Cancelar"),

    [UI_MENU_TITLE] = "Ajustes",
    [UI_MENU_TAB_SCREEN] = "Pantalla",
    [UI_MENU_TAB_GAME] = "Juego",
    [UI_MENU_TAB_MODS] = "Mods",
    [UI_MENU_TAB_SOUND] = "Sonido",
    [UI_MENU_TAB_CONTROLS] = "Controles",
    [UI_MENU_TAB_AMIIBO] = "Amiibo",
    [UI_MENU_TAB_ADVANCED] = "Avanzado",
    [UI_MENU_CONTINUE] = "Continuar",
    [UI_MENU_QUIT] = "Salir del juego",
    [UI_MENU_ON] = "Sí",
    [UI_MENU_OFF] = "No",
    [UI_MENU_AUTO] = "Automático",
    [UI_MENU_DEFAULT_MARK] = "predeterminado",
    [UI_MENU_AFTER_RESTART] = "tras reiniciar",
    [UI_MENU_SET_BY_ENV] = "fijado por una variable de entorno",
    [UI_MENU_SAVE_FAILED] = "no se pudieron guardar los ajustes",
    [UI_MENU_VERSION] = "TotK Recomp %s, juego %s",
    [UI_MENU_UPDATES] = "Actualizaciones",
    [UI_MENU_UPDATE_DESC] = "Busca una nueva versión de TotK Recomp y elige un canal de actualizaciones.",
    [UI_MENU_UPDATE_CHECK] = "Buscar actualizaciones",
    [UI_MENU_UPDATE_STABLE] = "Estable",
    [UI_MENU_UPDATE_PREVIEW] = "Preliminar",
    [UI_MENU_UPDATE_CHECKING] = "Buscando actualizaciones...",
    [UI_MENU_UPDATE_CURRENT] = "Tienes la última versión.",
    [UI_MENU_UPDATE_AVAILABLE] = "Actualización disponible: %s",
    [UI_MENU_UPDATE_FAILED] = "Error de actualización. Comprueba la conexión e inténtalo de nuevo.",
    [UI_MENU_UPDATE_INSTALL] = "Actualizar",
    [UI_MENU_UPDATE_WARNING] = "Guarda la partida antes de continuar. El juego se cerrará cuando termine la descarga.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Descargando...",
    [UI_MENU_UPDATE_NOTES] = "Novedades",
    [UI_MENU_FULLSCREEN] = "Pantalla completa",
    [UI_MENU_FULLSCREEN_DESC] = "El juego ocupa toda la pantalla; F11 la alterna.",
    [UI_MENU_WINDOW_SIZE] = "Tamaño de la ventana",
    [UI_MENU_WINDOW_SIZE_DESC] = "Tamaño de la ventana del juego fuera de la pantalla completa.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Personalizado",
    [UI_MENU_PRESENT] = "Presentación",
    [UI_MENU_PRESENT_DESC] = "Cómo llegan a la pantalla los fotogramas terminados.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox",
    [UI_MENU_PRESENT_VSYNC] = "VSync",
    [UI_MENU_PRESENT_IMMEDIATE] = "Inmediato",
    [UI_MENU_PRESENT_IN_USE] = "en uso: %s",
    [UI_MENU_GPU] = "Tarjeta gráfica",
    [UI_MENU_GPU_DESC] = "El dispositivo Vulkan que dibuja el juego.",
    [UI_MENU_GPU_AUTO] = "Automática",
    [UI_MENU_PERF_OVERLAY] = "Indicador de rendimiento",
    [UI_MENU_PERF_OVERLAY_DESC] = "Fotogramas por segundo en la esquina superior derecha. Completo añade tiempos de "
                                  "fotograma con un gráfico, carga de CPU, GPU y memoria, temperaturas y las esperas "
                                  "del hilo de renderizado. F10 cambia de modo.",
    [UI_MENU_PERF_OFF] = "No",
    [UI_MENU_PERF_FPS] = "FPS",
    [UI_MENU_PERF_FULL] = "Completo",
    [UI_PERF_LINE_FPS] = "%.0f fps",
    [UI_PERF_LINE_FPS_GEN] = "%.0f fps dibujados, %.0f mostrados",
    [UI_MENU_GRAPHICS] = "Imagen",
    [UI_MENU_OUTPUT_RES] = "Resolución del juego",
    [UI_MENU_OUTPUT_RES_DESC] = "El tamaño en el que el juego dibuja su imagen e interfaz. Por encima de 1920 x 1080 "
                                "el juego necesita más memoria de vídeo y tiempo de GPU. Un formato más ancho (21:9) "
                                "amplía la vista de la cámara y lleva el HUD a las esquinas de la pantalla; uno más "
                                "alto (16:10, Steam Deck) lo lleva a los bordes superior e inferior.",
    [UI_MENU_HUD_WIDTH] = "Ancho del HUD",
    [UI_MENU_HUD_WIDTH_DESC] = "En una pantalla más ancha que 16:9, cuánto se separan los lados izquierdo y derecho "
                               "del HUD. Pantalla completa los lleva a los bordes de la pantalla; 21:9 o 16:9 "
                               "mantiene el HUD en el centro de la pantalla con esa forma. Una distribución que falte "
                               "se crea en segundo plano y se usa tras reiniciar.",
    [UI_MENU_HUD_WIDTH_FULL] = "Pantalla completa",
    [UI_MENU_RENDER_SCALE] = "Escala de renderizado 3D",
    [UI_MENU_RENDER_SCALE_DESC] = "Tamaño de la escena 3D respecto a la resolución del juego; el FSR del juego la "
                                  "escala a ese tamaño. Por encima del 100 % suaviza los bordes dentados "
                                  "(supermuestreo) con un alto coste de GPU.",
    [UI_MENU_RENDER_SCALE_GAME] = "Juego (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Resolución dinámica",
    [UI_MENU_DYNAMIC_RES_DESC] = "Permite que el juego baje la escena 3D al 90 o al 80 %. Decide según una estimación "
                                 "hecha para Switch que no tiene en cuenta tu GPU, así que las escenas amplias bajan "
                                 "incluso en un PC rápido. No: mantiene la escala de renderizado.",
    [UI_MENU_UPSCALER] = "Escalado a la ventana",
    [UI_MENU_UPSCALER_DESC] = "Cómo se escala la imagen cuando la ventana es mayor que la resolución del juego. FSR "
                              "mantiene los bordes y los detalles más nítidos que el bilineal.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1",
    [UI_MENU_UPSCALER_BILINEAR] = "Bilineal",
    [UI_MENU_ASPECT] = "Forma de la imagen",
    [UI_MENU_ASPECT_DESC] = "Cuando la forma de la ventana difiere de la de la resolución del juego (una imagen 16:9 "
                            "en una pantalla 21:9): mantener la forma con franjas negras o estirarla sobre la ventana.",
    [UI_MENU_ASPECT_FIT] = "Franjas negras",
    [UI_MENU_ASPECT_STRETCH] = "Estirar",
    [UI_MENU_MOVIE_ASPECT] = "Forma de vídeos",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Cuando la resolución del juego no es 16:9: mantener la forma propia de los vídeos "
                                  "de las cinemáticas con franjas negras o estirarlos sobre toda la imagen. Se aplica "
                                  "desde el siguiente vídeo.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Franjas negras",
    [UI_MENU_MOVIE_ASPECT_STRETCH] = "Estirar",
    [UI_MENU_FOV] = "Campo de visión",
    [UI_MENU_FOV_DESC] = "Cuánto del mundo muestra la cámara, en porcentaje del propio del juego. Solo la versión "
                         "1.4.3 del juego.",
    [UI_MENU_VERT_PLUS] = "Mantener el ancho de 16:9",
    [UI_MENU_VERT_PLUS_DESC] = "En pantallas más estrechas que 16:9 (Steam Deck, 16:10, 4:3), la cámara muestra el mismo ancho del mundo que en 16:9, y más por arriba y por abajo. Sin efecto en 16:9 o más ancho.",
    [UI_MENU_SHADOW_RES] = "Tamaño del mapa de sombras",
    [UI_MENU_SHADOW_RES_DESC] = "Tamaño del mapa de sombras del sol. El tamaño del juego cambia con la vista, hasta "
                                "unos 400 cerca del suelo, por lo que las sombras de las hojas se ven pixeladas y "
                                "saltan; un tamaño fijo las mantiene quietas y más nítidas. Por encima de 1024 las "
                                "sombras cuestan más tiempo de GPU y memoria de vídeo.",
    [UI_MENU_SHADOW_RES_GAME] = "Juego (variable)",
    [UI_MENU_ANISO] = "Filtrado de texturas",
    [UI_MENU_ANISO_DESC] = "Filtrado anisótropo de las texturas: el suelo, los caminos y las paredes vistos en ángulo "
                           "rasante siguen nítidos en la distancia en lugar de difuminarse. Juego: el nivel que pide "
                           "el juego, como en Switch.",
    [UI_MENU_ANISO_GAME] = "Juego",
    [UI_MENU_LOD_STEADY] = "Detalle estable con carga",
    [UI_MENU_LOD_STEADY_DESC] = "Omite el ajuste del juego que reduce el detalle de modelos y texturas cuando bajan "
                                "los fotogramas por segundo, como hace el mod de emulador Disable LOD Quality "
                                "Reduction. Versiones 1.1.0, 1.2.1 y 1.4.3 del juego. Déjalo desactivado en PC poco "
                                "potentes: ahí esa reducción mantiene los fotogramas por segundo.",
    [UI_MENU_SHARPNESS] = "Nitidez de FSR",
    [UI_MENU_SHARPNESS_DESC] = "Enfoque tras el escalado FSR; 0 lo desactiva.",
    [UI_MENU_COLOR] = "Color",
    [UI_MENU_COLOR_PRESET] = "Perfil de color",
    [UI_MENU_COLOR_PRESET_DESC] = "Fija los cuatro valores de abajo. Vivo: más contraste y saturación, sombras algo "
                                  "más abiertas (pensado para pantallas OLED). Claridad: algo más de contraste, "
                                  "saturación y brillo. Cambiar un valor pasa el perfil a Personalizado. El HUD "
                                  "cambia con la imagen; este menú no.",
    [UI_MENU_COLOR_DEFAULT] = "El del juego",
    [UI_MENU_COLOR_VIVID] = "Vivo (OLED)",
    [UI_MENU_COLOR_CLARITY] = "Claridad",
    [UI_MENU_COLOR_CUSTOM] = "Personalizado",
    [UI_MENU_COLOR_BRIGHTNESS] = "Brillo",
    [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Se suma a cada color; 0 lo deja igual.",
    [UI_MENU_COLOR_CONTRAST] = "Contraste",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Aleja los colores del gris medio (por encima del 100 %) o los acerca; 100 % los "
                                    "deja igual.",
    [UI_MENU_COLOR_SATURATION] = "Saturación",
    [UI_MENU_COLOR_SATURATION_DESC] = "Intensidad del color frente al gris; 100 % la deja igual.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Por debajo de 1 aclara los tonos oscuros y medios, por encima de 1 los oscurece; 1 "
                                 "los deja igual.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "Salida HDR",
    [UI_MENU_HDR_DESC] = "Luces brillantes en una pantalla HDR. Requiere el HDR activado en Windows («Usar HDR») o un "
                         "compositor Wayland con gestión del color; sin él la imagen sigue en SDR. Se aplica tras "
                         "reiniciar. El perfil de color de arriba es para SDR y no se usa en HDR.",
    [UI_MENU_HDR_PEAK] = "Brillo máximo",
    [UI_MENU_HDR_PEAK_DESC] = "El pico de tu pantalla en nits; las luces más brillantes se detienen ahí.",
    [UI_MENU_HDR_GAME] = "Brillo del juego",
    [UI_MENU_HDR_GAME_DESC] = "Nits del blanco de la imagen (blanco papel). 203 es la referencia HDR; súbelo en una "
                              "habitación luminosa.",
    [UI_MENU_HDR_UI] = "Brillo del HUD y del menú",
    [UI_MENU_HDR_UI_DESC] = "Nits del blanco del HUD y de este menú.",
    [UI_MENU_HDR_HUE] = "Corrección del tono de luces",
    [UI_MENU_HDR_HUE_DESC] = "Los colores brillantes, como el fuego y las chispas, tienden al blanco como en la "
                             "propia imagen SDR del juego, coincidiendo con la luz que emiten; 0 los mantiene "
                             "totalmente saturados.",
    [UI_MENU_SHADOW_SCALE] = "Resolución de sombras",
    [UI_MENU_SHADOW_SCALE_DESC] = "Dibuja los mapas de sombras del sol tantas veces más grandes por lado que los "
                                  "960x960 del juego: bordes de sombra y sombras de hojas más nítidos. Se aplica en "
                                  "el próximo inicio.",
    [UI_MENU_PCSS] = "Sombras suaves",
    [UI_MENU_PCSS_DESC] = "Sombras del sol nítidas donde un objeto toca el suelo y más suaves cuanto más lejos cae la "
                          "sombra (PCSS). 0 mantiene el filtro del juego. Se aplica en el próximo inicio.",
    [UI_MENU_CONTACT_SHADOWS] = "Sombras de contacto",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Pequeñas sombras del sol que los mapas de sombras no captan: en los pies, bajo "
                                     "las piedras, en la hierba y en los pliegues. Calculadas en pantalla tras la "
                                     "iluminación. Se aplica en el próximo inicio.",
    [UI_MENU_SHADOW_RANGE] = "Alcance de las cascadas de sombras",
    [UI_MENU_SHADOW_RANGE_DESC] = "Aleja los escalones donde las sombras se vuelven más suaves (20, 40, 80 y 160 m en "
                                  "el juego). Reparte el mapa de sombras sobre más terreno: sube también la "
                                  "resolución de sombras. Se aplica en el próximo inicio.",
    [UI_MENU_GRASS_RANGE] = "Alcance de hierba",
    [UI_MENU_GRASS_RANGE_DESC] = "Hasta qué distancia alrededor de la cámara crece la hierba (en el juego: 62,5 m). "
                                 "Más mantiene visible la hierba de los prados más lejos en lugar de hacerla crecer "
                                 "justo delante de ti; menos dibuja menos hierba. En la versión 1.4.3 del juego "
                                 "también aleja el punto donde aparecen las briznas: llegan la raíz cuadrada del valor "
                                 "más lejos (el doble a 400 %), y los valores altos dibujan más hierba lejana, lo que "
                                 "cuesta tiempo de CPU y de GPU. Se aplica en el próximo inicio.",
    [UI_MENU_GRASS_FADE] = "Aparición gradual de la hierba",
    [UI_MENU_GRASS_FADE_DESC] = "La hierba cercana, las flores y las piedras pequeñas aparecen poco a poco al "
                                "acercarte. En el juego aparecen de golpe. Solo en la versión 1.4.3 del juego.",
    [UI_MENU_DRAW_DISTANCE] = "Distancia de dibujo",
    [UI_MENU_DRAW_DISTANCE_DESC] = "Hasta dónde el juego mantiene el escenario estático (objetos de terreno, árboles, rocas, ruinas, cuevas). "
                                   "Más alto escala los radios de visualización y carga (1,20x, 1,35x, 1,50x) y ensancha la "
                                   "banda LOD media (50 -> 60, 70, 80 m). Radio de visualización máx. 1000 m; radio de "
                                   "carga al menos 20 m más y máx. 1050 m. Se aplica en el próximo inicio.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Sutil (1,20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Equilibrado (1,35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Extendida (1,50x)",
    [UI_MENU_DLSS_PRESET] = "Modelo DLSS",
    [UI_MENU_DLSS_PRESET_DESC] = "Qué modelo de DLSS se usa. Automático sigue el consejo de NVIDIA para cada modo: K "
                                 "para DLAA, Calidad y Equilibrado, M para Rendimiento, L para Ultrarrendimiento. J: "
                                 "algo menos de estelas tras los personajes en movimiento y algo más de parpadeo. K: "
                                 "el modelo más nítido en todos los modos. M: el modelo más reciente de NVIDIA, más "
                                 "estable, cuesta más en las RTX 20 y 30. L: el modelo que NVIDIA ajusta para "
                                 "Ultrarrendimiento. Se aplica al momento.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automático",
    [UI_MENU_DLSS_PRESET_K] = "K (más nítido)",
    [UI_MENU_DLSS_PRESET_J] = "J (menos estelas)",
    [UI_MENU_DLSS_PRESET_M] = "M (más estable, más lento)",
    [UI_MENU_DLSS_PRESET_L] = "L (para Ultrarrendimiento)",
    [UI_MENU_DLSS_CHARS] = "Estelas de personajes en DLSS",
    [UI_MENU_DLSS_CHARS_DESC] = "Reduce las leves estelas tras los personajes y animales en movimiento y lo que "
                                "llevan: ahí DLSS toma menos de los fotogramas anteriores. Más fuerte elimina más "
                                "estelas y deja esos bordes algo menos suaves. Se aplica al momento.",
    [UI_MENU_DLSS_CHARS_OFF] = "No",
    [UI_MENU_DLSS_CHARS_LIGHT] = "Leve",
    [UI_MENU_DLSS_CHARS_MEDIUM] = "Medio",
    [UI_MENU_DLSS_CHARS_FULL] = "Completo",
    [UI_MENU_DLSS] = "Modo de escalado",
    [UI_MENU_DLSS_DESC] = "Nativo suaviza los bordes de la escena 3D a resolución completa. Calidad, Equilibrado, "
                          "Rendimiento y Ultrarrendimiento la dibujan al 67, 58, 50 y 33 % y dejan que el escalador "
                          "(DLSS o FSR 3.1) la amplíe, lo que ahorra tiempo de GPU; sustituyen a la escala de "
                          "renderizado 3D. Se aplica al momento.",
    [UI_MENU_DLSS_DLAA] = "Nativo",
    [UI_MENU_DLSS_QUALITY] = "Calidad",
    [UI_MENU_DLSS_BALANCED] = "Equilibrado",
    [UI_MENU_DLSS_PERFORMANCE] = "Rendimiento",
    [UI_MENU_DLSS_ULTRA] = "Ultrarrendimiento",
    [UI_MENU_FXAA] = "Antialiasing del juego (FXAA)",
    [UI_MENU_FXAA_DESC] = "El suavizado de bordes FXAA del propio juego. Difumina un poco los detalles finos; con "
                          "DLAA no hace falta.",
    [UI_MENU_REFLEX] = "Baja latencia",
    [UI_MENU_REFLEX_DESC] = "Reduce la latencia del sistema. Sí usa NVIDIA Reflex (VK_NV_low_latency2); Sí + Boost mantiene además altas las frecuencias de la GPU NVIDIA en escenas limitadas por la CPU. Automático usa Reflex en NVIDIA y AMD Anti-Lag 2 (VK_AMD_anti_lag) en AMD. Se aplica tras reiniciar.",
    [UI_MENU_REFLEX_AUTO] = "Automático",
    [UI_MENU_REFLEX_OFF] = "No",
    [UI_MENU_REFLEX_ON] = "Sí",
    [UI_MENU_REFLEX_BOOST] = "Sí + Boost",
    [UI_MENU_SCENE_UPSCALER] = "Escalador de escena 3D",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Un escalador temporal para la escena 3D: bordes más suaves y menos centelleo, y "
                                    "en un modo por debajo de Nativo dibuja la escena más pequeña y la amplía, lo que "
                                    "ahorra tiempo de GPU. NVIDIA DLSS necesita una GPU NVIDIA RTX y " DLSS_FILE " "
                                    "junto a " EXE_FILE "; AMD FSR 3.1 funciona en cualquier GPU. No: mantiene el "
                                    "escalado y el FXAA propios del juego. El HUD no se toca; el escalado y la "
                                    "nitidez de arriba siguen ajustando la imagen del juego a la ventana. Se aplica "
                                    "tras reiniciar.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "No",
    [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: necesita una GPU NVIDIA RTX",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: falta " DLSS_FILE,
    [UI_MENU_FSR_SHARPNESS] = "Nitidez de FSR",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Nitidez de la escena 3D tras AMD FSR 3.1 o FSR 4; 0 la desactiva.",
    [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: no disponible para esta GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: faltan las bibliotecas FSR de AMD",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: solo en Windows",
    [UI_MENU_SCENE_UPSCALER_XESS] = "Intel XeSS",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_GPU] = "XeSS: no disponible para esta GPU",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_DLL] = "XeSS: falta libxess.dll",
    [UI_MENU_SCENE_UPSCALER_NO_XESS_OS] = "XeSS: solo en Windows",
    [UI_MENU_FPS_LIMIT] = "Límite de fotogramas",
    [UI_MENU_FPS_LIMIT_DESC] = "El máximo de fotogramas por segundo que dibuja el juego. Por encima de 60 es "
                               "experimental y requiere «Velocidad del juego según el reloj».",
    [UI_MENU_FPS_30] = "30 FPS",
    [UI_MENU_FPS_40] = "40 FPS",
    [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS",
    [UI_MENU_FPS_72] = "72 FPS",
    [UI_MENU_FPS_80] = "80 FPS",
    [UI_MENU_FPS_90] = "90 FPS",
    [UI_MENU_FPS_120] = "120 FPS",
    [UI_MENU_FPS_144] = "144 FPS",
    [UI_MENU_FPS_DISPLAY] = "Frecuencia del monitor",
    [UI_MENU_FPS_DISPLAY_HZ] = "Frecuencia del monitor (%.0f Hz)",
    [UI_MENU_FRAME_QUEUE] = "Cola de fotogramas",
    [UI_MENU_FRAME_QUEUE_DESC] = "El juego empieza un fotograma mientras el anterior espera su turno en pantalla: "
                                 "muchos menos fotogramas perdidos en el límite, hasta un fotograma más de latencia "
                                 "de los controles. Se aplica al momento.",
    [UI_MENU_FRAME_GEN] = "Generación de fotogramas",
    [UI_MENU_FRAME_GEN_OFF] = "No",
    [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Una imagen generada entre cada dos que dibuja el juego: el doble de imágenes en "
                               "pantalla, el juego a la mitad del límite de fotogramas y los controles, alrededor de "
                               "medio fotograma más tarde. Para pantallas de 120 Hz o más. No funciona con HDR. "
                               "Se aplica al momento.",
    [UI_MENU_REALTIME] = "Velocidad del juego según el reloj",
    [UI_MENU_REALTIME_DESC] = "Avanza el juego según el tiempo real, para que un fotograma lento no ralentice el "
                              "juego.",
    [UI_MENU_CLOTH_REALTIME] = "Telas según el reloj",
    [UI_MENU_CLOTH_REALTIME_DESC] = "Avanza también las telas y el pelo según el tiempo real.",
    [UI_MENU_HIGHFPS_FIX] = "Correcciones para muchos FPS",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corrige la física que falla por encima de 30 fotogramas por segundo y los objetos "
                                 "que se quedan transparentes o invisibles por encima de 60.",
    [UI_MENU_CLIMB_FIX] = "Corrección de escalada",
    [UI_MENU_CLIMB_FIX_DESC] = "Mantiene la escalada por paredes y escaleras a velocidad completa por encima de 60 "
                               "fotogramas por segundo, para que Link llegue arriba.",
    [UI_MENU_GAME_LANG] = "Idioma del juego",
    [UI_MENU_GAME_LANG_DESC] = "Idioma de los textos y las voces del juego.",
    [UI_MENU_GAME_LANG_AUTO] = "Automático",
    [UI_MENU_OPERATION_MODE] = "Modo de la consola",
    [UI_MENU_OPERATION_MODE_DESC] = "Si el juego cree que funciona en modo TV o en modo portátil.",
    [UI_MENU_MODE_DOCKED] = "Modo TV",
    [UI_MENU_MODE_HANDHELD] = "Modo portátil",
    [UI_MENU_ASSUME_FOCUS] = "Seguir en segundo plano",
    [UI_MENU_ASSUME_FOCUS_DESC] = "Sí (predeterminado): el juego sigue mientras estás en otra ventana, y el teclado "
                                  "no responde hasta que la ventana vuelve al frente. No: se pausa cuando su ventana "
                                  "pierde el foco, como en Switch al pulsar Home; una carga interrumpida así puede "
                                  "quedarse bloqueada.",
    [UI_MENU_SAVE_PROFILE] = "Perfil de guardado", [UI_MENU_PLAYER] = "Jugador %d",
    [UI_MENU_SAVE_PROFILE_DESC] = "Cada jugador tiene sus propias partidas guardadas, guardados rápidos y tiempo de juego. Cambiar de perfil reinicia el juego.",
    [UI_MENU_PLAY_TIME] = "Tiempo de juego",
    [UI_MENU_PLAY_TIME_DESC] = "Tiempo en el juego en todas las sesiones, contado mientras la ventana del juego tiene "
                               "el foco y el juego dibuja fotogramas. Se guarda en playtime.txt en la carpeta del "
                               "perfil, junto a las partidas guardadas.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min",
    [UI_MENU_PLAY_TIME_SESSION] = "esta sesión: %s",
    [UI_MENU_MODS_BUILTIN] = "Incluidos en el port",
    [UI_MENU_MODS_INSTALLED] = "Mods instalados",
    [UI_MENU_MODS_NONE] = "Aún no hay mods. Descomprime un mod en la carpeta mods, una carpeta por mod con su carpeta "
                          "romfs dentro, y reinicia el juego. TKMM también puede exportar ahí sus mods combinados en "
                          "una carpeta.",
    [UI_MENU_MODS_OPEN] = "Abrir carpeta de mods",
    [UI_MENU_MODS_OPEN_DESC] = "Muestra la carpeta de la que el juego carga los mods. Se crea si falta.",
    [UI_MENU_MODS_ROW_DESC] = "Archivos del juego que sustituye: %u. Archivos nuevos que añade: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u de sus archivos vienen de %s, que está más arriba en la lista.",
    [UI_MENU_MODS_MOVE_HINT] = "El botón superior o Ctrl+Arriba lo sube, el botón izquierdo o Ctrl+Abajo lo baja. "
                               "Cuando dos mods cambian el mismo archivo, gana el de más arriba. Los cambios se "
                               "aplican tras reiniciar.",
    [UI_MENU_MODS_EMPTY] = "Esta carpeta no tiene archivos romfs, exefs ni cheats.",
    [UI_MENU_MODS_SUBSDK] = "Este mod trae su propio código de juego (un plugin subsdk o un main sustituido). El port "
                            "no puede cargar módulos de código, así que todo el mod queda desactivado.",
    [UI_MENU_MODS_EXEFS_LATER] = "Este mod parchea el código del juego (exefs). El juego incorpora los parches en el "
                                 "próximo inicio (una reconstrucción de unos minutos); hasta entonces todo el mod "
                                 "queda desactivado.",
    [UI_MENU_MODS_CHEATS] = "Trucos: %d. Actívalos en la pestaña Trucos.",
    [UI_MENU_MODS_CHEATS_FILE] = "Los trucos para esta versión del juego se leen al iniciar desde cheats\\%s en este "
                                 "mod.",
    [UI_MENU_MODS_BAD_NAME] = "El nombre de la carpeta contiene |, que la lista de mods usa entre nombres. Cambia el "
                              "nombre de la carpeta.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u de sus archivos son para otra versión del juego y se omiten. Busca una versión "
                                   "de este mod para tu versión del juego.",
    [UI_MENU_MODS_UNUSED] = "sin usar",
    [UI_MENU_MODS_FPS60] = "Parche de 60 FPS",
    [UI_MENU_MODS_FPS60_DESC] = "El parche propio del port para 60 fotogramas por segundo. Se ajusta con el límite de "
                                "fotogramas en la pestaña Juego.",
    [UI_MENU_MODS_RES] = "Parche de resolución",
    [UI_MENU_MODS_RES_DESC] = "El parche propio del port para resoluciones por encima de 1080p. Se ajusta con la "
                              "resolución del juego en la pestaña Pantalla.",
    [UI_MENU_MODS_QUICKMENU] = "Corrección del menú rápido",
    [UI_MENU_MODS_QUICKMENU_DESC] = "La corrección del port para el fondo negro de los menús de armas, escudos y "
                                    "materiales a 60 FPS.",
    [UI_MENU_VOLUME] = "Volumen",
    [UI_MENU_VOLUME_DESC] = "Volumen general del juego.",
    [UI_MENU_VOLUME_MUSIC] = "Volumen de música",
    [UI_MENU_VOLUME_MUSIC_DESC] = "Volumen de la música de fondo.",
    [UI_MENU_VOLUME_SFX] = "Volumen de efectos",
    [UI_MENU_VOLUME_SFX_DESC] = "Volumen de los efectos de sonido.",
    [UI_MENU_VOLUME_VOICE] = "Volumen de voces",
    [UI_MENU_VOLUME_VOICE_DESC] = "Volumen de las voces de los personajes.",
    [UI_MENU_AUDIO_CHANNELS] = "Altavoces",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Salida estéreo o envolvente 5.1. Automático elige 5.1 cuando la configuración de "
                                    "altavoces de Windows tiene seis canales o más. Se aplica tras reiniciar.",
    [UI_MENU_CHANNELS_AUTO] = "Automático",
    [UI_MENU_CHANNELS_STEREO] = "Estéreo",
    [UI_MENU_CHANNELS_51] = "Envolvente 5.1",
    [UI_MENU_AUDIO_DEVICE] = "Dispositivo de salida",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Dónde suena el sonido. Predeterminado del sistema sigue al dispositivo "
                                  "predeterminado de Windows. Si el dispositivo elegido se desconecta, se usa el "
                                  "predeterminado del sistema hasta que vuelva. Se aplica al momento.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "Predeterminado del sistema",
    [UI_MENU_MOTION] = "Control por movimiento",
    [UI_MENU_MOTION_DESC] = "Apuntar con el giroscopio del mando.",
    [UI_MENU_GYRO_CALIBRATION] = "Calibración del giroscopio",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Resta la deriva del mando en reposo, medida con la fila de calibración de "
                                      "abajo. Los valores medidos siguen guardados cuando esto está desactivado.",
    [UI_MENU_GYRO_CALIBRATE] = "Calibrar giroscopio",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Mide la deriva del giroscopio en reposo y la elimina. Deja el mando apoyado o "
                                    "mantenlo quieto durante dos segundos.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Calibrando...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, calibrado",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Calibración fallida",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "El mando se movió: mantenlo quieto y vuelve a intentarlo",
    [UI_MENU_GYRO_AUTO_BIAS] = "Aprender la deriva en reposo",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Aprende la deriva que queda en el giroscopio cada vez que el mando está quieto "
                                    "sobre una mesa, y la resta. Para una mira del arco que se desliza lentamente "
                                    "incluso tras calibrar. No aprende de un mando sostenido en la mano. Experimental.",
    [UI_MENU_RUMBLE_STRENGTH] = "Intensidad de la vibración",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "Con qué fuerza vibra el mando.",
    [UI_MENU_RUMBLE_CURVE] = "Curva de vibración",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Los valores bajos refuerzan la vibración débil.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Vibración de gatillos (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Hace vibrar también los gatillos de un mando Xbox.",
    [UI_MENU_PERF_OVERLAY_PAD] = "Atajo de la superposición de rendimiento",
    [UI_MENU_PERF_OVERLAY_PAD_DEFAULT] = "Predeterminado (L3 + R3)",
    [UI_MENU_GROUP_SHORTCUTS] = "Atajos",
    [UI_MENU_PAD_GUIDE] = "Home / Guide",
    [UI_MENU_MENU_KEY] = "Tecla del menú de ajustes",
    [UI_MENU_MENU_KEY_DESC] = "Tecla del teclado que abre y cierra el menú de ajustes. Supr la desactiva.",
    [UI_MENU_MENU_ESC] = "Esc abre el menú de ajustes",
    [UI_MENU_MENU_ESC_DESC] = "Al desactivarlo, Esc no abre el menú ni libera el cursor durante el juego. Esc sigue cerrando el menú abierto.",
    [UI_MENU_MENU_PAD] = "Botón del menú de ajustes",
    [UI_MENU_MENU_PAD_DESC] = "Botón o combinación del mando que abre y cierra el menú de ajustes.",
    [UI_MENU_PERF_OVERLAY_KEY] = "Tecla de la superposición de rendimiento",
    [UI_MENU_PERF_OVERLAY_KEY_DESC] = "Tecla del teclado que alterna la superposición de rendimiento (No, FPS, Completa). Supr la desactiva.",
    [UI_MENU_PERF_OVERLAY_PAD_DESC] = "Predeterminado: pulsar ambos sticks alterna la superposición. No: ambos clics "
                                     "llegan al juego normalmente. F10 sigue alternando la superposición.",
    [UI_MENU_PAD_LAYOUT] = "Distribución de botones",
    [UI_MENU_PAD_LAYOUT_DESC] = "Qué botón es A. Nintendo: el derecho, como en Switch. Xbox: el inferior, como está "
                                "rotulado en un mando Xbox (cruz en un mando PlayStation). Automático elige Nintendo "
                                "para mandos con rótulos de Nintendo y Xbox para los demás. El mando que muestran los "
                                "avisos del juego se elige en Iconos de botones.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automático",
    [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A a la derecha)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A abajo)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "en uso: %s",
    [UI_MENU_PROMPTS] = "Iconos de botones",
    [UI_MENU_PROMPTS_DESC] = "De qué mando son los botones que muestran los avisos del juego. Nintendo: los del "
                             "propio juego. Xbox: LB, RB, LT, RT, Menu, View y una cruceta, y A, B, X e Y según el "
                             "rótulo del botón que pulsa la distribución de arriba (con Nintendo (A a la derecha) el "
                             "botón derecho está rotulado B, así que los avisos de A muestran B). PlayStation: las "
                             "formas de un mando PlayStation (○ × △ □, L1, R1, L2, R2, Options y Share), en el botón "
                             "que pulsa la distribución de arriba. PC: las teclas y botones del ratón de la "
                             "distribución predeterminada del teclado (E, Mayús, Espacio, clic izquierdo...) y el "
                             "ratón para la cámara. El juego lee sus avisos al iniciar, así que cambian tras "
                             "reiniciar. Forman parte de los archivos del juego, así que un botón que reasignes en "
                             "Controles mantiene su aviso anterior en pantalla.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo",
    [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation",
    [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_AUTO] = "Automático",
    [UI_MENU_PROMPTS_LIVE] = "En directo (el dispositivo en uso)",
    [UI_MENU_PROMPTS_MISSING] = "faltan archivos de iconos: vuelve a ejecutar el instalador",
    [UI_MENU_PROMPTS_FAILED] = "archivos de iconos dañados: vuelve a ejecutar el instalador",
    [UI_MENU_PROMPTS_RESTART] = "los iconos cambian tras reiniciar",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "desactivado con una resolución del juego que no es 16:9",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "no hay distribución para esta forma: vuelve a ejecutar el instalador",
    [UI_MENU_OUTPUT_RES_PREPARING] = "distribución creándose en segundo plano; se usará en el próximo inicio",
    [UI_MENU_PROMPTS_PREPARING] = "archivos de iconos creándose en segundo plano; se usarán en el próximo inicio",
    [UI_MENU_PREPARE_RETRY] = "Reintentar",
    [UI_MENU_PREPARE_RETRY_DESC] = "Vuelve a iniciar las herramientas del instalador para crear en segundo plano la "
                                   "distribución de la interfaz o los archivos de iconos de botones que faltan. El "
                                   "juego sigue funcionando; los usará desde su próximo inicio.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "las herramientas del instalador no se iniciaron: vuelve a ejecutar el instalador",
    [UI_MENU_PROMPTS_OFF_MODS] = "desactivado: un mod RomFS sustituye sus archivos",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "desactivado mientras TOTK_ROMFS_PATCHES esté definido",
    [UI_MENU_RESTART] = "Reiniciar ahora",
    [UI_MENU_RESTART_DESC] = "Cierra el juego y lo vuelve a iniciar con los nuevos iconos. Se pierde el progreso "
                             "desde tu último guardado.",
    [UI_MENU_RESTART_CONFIRM] = "¿Reiniciar el juego ahora? Se pierde el progreso desde tu último guardado.",
    [UI_MENU_RESTART_YES] = "Reiniciar",
    [UI_MENU_RESTART_SAVING] = "El juego está guardando: podrás reiniciar en un momento.",
    [UI_MENU_GROUP_STICKS] = "Sticks analógicos",
    [UI_MENU_LSTICK_DEADZONE] = "Zona muerta del stick izquierdo",
    [UI_MENU_RSTICK_DEADZONE] = "Zona muerta del stick derecho",
    [UI_MENU_STICK_DEADZONE_DESC] = "Cuánto debe moverse un stick antes de que el juego lo note. Súbela si el "
                                    "personaje o la cámara se mueven solos: suelta el stick, lee «stick ahora» y pon "
                                    "la zona muerta unos puntos por encima.",
    [UI_MENU_STICK_DEADZONE_NOW] = "stick ahora: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Cámara con ratón",
    [UI_MENU_MOUSE_MODE_DESC] = "Directo: la cámara gira según cuánto se mueve el ratón, como en un juego de PC, sin "
                                "zona muerta ni curva de stick. Emulación de stick: el ratón actúa como el stick derecho.",
    [UI_MENU_MOUSE_STICK] = "Emulación de stick",
    [UI_MENU_MOUSE_DIRECT] = "Directo",
    [UI_MENU_MENU_CURSOR] = "Ratón en los menús del juego",
    [UI_MENU_MENU_CURSOR_DESC] = "En los menús propios del juego (pantalla de título, inventario, tiendas, opciones "
                                 "de diálogo) aparece el puntero: se selecciona el elemento bajo él, el clic "
                                 "izquierdo confirma y el derecho vuelve atrás. Solo si lo último que se usó fue el "
                                 "ratón o una tecla, así que con un mando los menús no cambian (versión 1.4.3 del "
                                 "juego).",
    [UI_MENU_MAP_CLICK] = "Clic izquierdo en el mapa",
    [UI_MENU_MAP_CLICK_DESC] = "En el mapa de la tableta Sheikah, el botón izquierdo del ratón pulsa A en el cursor "
                               "del mapa en lugar del botón al que está asignado (predeterminado: Y). Requiere «Ratón "
                               "en los menús del juego» (versión 1.4.3 del juego).",
    [UI_MENU_DIALOGUE_CLICK] = "Clics en diálogos",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "Mientras hay un cuadro de diálogo abierto, el clic izquierdo pulsa B (continúa "
                                    "el texto y salta su animación) y el clic derecho pulsa A, en lugar de los "
                                    "botones a los que están asignados (predeterminados: Y, que abre el registro de "
                                    "diálogos, y ZL). Las opciones de diálogo mantienen el puntero: el clic izquierdo "
                                    "elige (versión 1.4.3 del juego).",
    [UI_MENU_POINTER_IMAGE] = "Puntero del juego",
    [UI_MENU_POINTER_IMAGE_DESC] = "Mientras el cursor no está capturado (menús del juego, este menú, tras Esc), la "
                                   "ventana muestra su propia punta de flecha dorada en lugar de la flecha del "
                                   "sistema, con un tamaño según la escala de la pantalla.",
    [UI_GAME_EXIT] = "Salir al escritorio",
    [UI_GAME_EXIT_CONFIRM] = "¿Salir al escritorio?\nSe perderá el progreso desde la última partida guardada.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "¿Salir al escritorio?",
    [UI_GAME_EXIT_YES] = "Al escritorio",
    [UI_MENU_EXIT_BUTTONS] = "Salir al escritorio en los menús del juego",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Muestra «Salir al escritorio» en la pestaña Sistema del menú de pausa (encima de la vuelta "
        "a la pantalla de título) y al final del menú de título, donde una Switch 2 sin el paquete "
        "de mejora muestra Nintendo Switch 2 Edition. Pregunta primero y luego cierra el juego como "
        "«Salir del juego»: se pierde el progreso desde la última partida guardada. Solo en la versión "
        "1.4.3 del juego.",
    [UI_GAME_EXIT_CLOSING] = "Cerrando el juego...",
    [UI_MENU_QUICKSAVE] = "Guardado y carga rápidos",
    [UI_MENU_QUICKSAVE_DESC] = "Una tecla guarda la partida al momento y otra carga ese guardado (las dos filas de "
                               "abajo: F6 y F7 de forma predeterminada, como en Half-Life), sin ningún menú en "
                               "pantalla. Solo teclas del teclado y del ratón, solo la versión 1.4.3 del juego. El "
                               "guardado rápido pide al juego uno de sus propios autoguardados, así que sustituye al "
                               "autoguardado más antiguo (el guardado manual se conserva), guarda una copia como "
                               "guardado rápido (la carpeta quicksave del perfil) y muestra \"Partida guardada\" en "
                               "la parte superior de la imagen. La carga rápida mantiene la imagen en \"Cargando el "
                               "guardado rápido\" mientras recorre fuera de la vista la lista de carga del juego, y "
                               "el juego carga el guardado rápido (unos 5 s). Donde el juego no haría un autoguardado "
                               "por sí mismo (una cinemática, un diálogo), no se guarda nada y la línea lo indica.",
    [UI_MENU_QUICKSAVE_KEY] = "Tecla de guardado rápido",
    [UI_MENU_QUICKLOAD_KEY] = "Tecla de carga rápida",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "La tecla que inicia el guardado rápido o la carga rápida; F6 y F7 de forma "
                                   "predeterminada, como en Half-Life. Selecciona la celda y pulsa cualquier tecla o "
                                   "botón del ratón; Supr deja esa acción sin tecla. Mientras el guardado rápido está "
                                   "activado, las dos teclas no hacen nada más (aparece una nota cuando una "
                                   "asignación también usa la tecla). totk.ini acepta cualquier nombre de tecla de "
                                   "las asignaciones (quicksave_key, quickload_key).",
    [UI_QS_SAVED] = "Partida guardada",
    [UI_QS_LOADING] = "Cargando el guardado rápido",
    [UI_QS_NOT_NOW] = "El guardado rápido no es posible ahora",
    [UI_QS_NONE] = "Aún no hay guardado rápido (la tecla de guardado rápido crea uno)",
    [UI_QS_FAILED] = "El guardado rápido falló: consulta totk.log",
    [UI_QS_LOAD_FAILED] = "La carga rápida falló: consulta totk.log",
    [UI_MENU_MOUSE_SENS] = "Sensibilidad de cámara con ratón",
    [UI_MENU_MOUSE_SENS_DESC] = "Lo rápido que el ratón gira la cámara.",
    [UI_MENU_WALK_KEY] = "Tecla de caminar",
    [UI_MENU_WALK_KEY_DESC] = "Mantenla pulsada para inclinar los sticks del teclado solo en parte, de modo que el "
                              "teclado camine en lugar de correr. La escala de caminar fija cuánto. El mando y el "
                              "ratón no se ven afectados.",
    [UI_MENU_WALK_KEY_TAKEN] = "también %s",
    [UI_MENU_TOGGLE_ZL] = "Alternar ZL",
    [UI_MENU_TOGGLE_ZL_DESC] = "Pulsa una vez la tecla o el botón del ratón asignado a ZL para mantenerlo pulsado y otra vez para soltarlo. El mando sigue igual.",
    [UI_MENU_WALK_SCALE] = "Escala de caminar",
    [UI_MENU_WALK_SCALE_DESC] = "La inclinación de los sticks del teclado mientras se mantiene la tecla de caminar. "
                                "La mitad es caminar, la inclinación completa correr.",
    [UI_MENU_FREECAM] = "Cámara libre",
    [UI_MENU_FREECAM_DESC] = "Permite que una combinación o una tecla de abajo separe la vista de Link y la haga "
                             "volar. Desactivada de forma predeterminada: así el código de cámara del juego funciona "
                             "tal como se publicó. Se aplica tras reiniciar. Versiones 1.1.0 y 1.4.3 del juego.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Activa «Cámara libre» arriba y reinicia",
    [UI_MENU_FREECAM_PAD] = "Botones de cámara libre",
    [UI_MENU_FREECAM_PAD_DESC] = "Botones del mando pulsados a la vez que pasan la vista por tres fases: se separa de "
                                 "Link y vuela, se queda donde se dejó mientras sigues jugando con Link, y vuelve. "
                                 "Mientras vuela, el juego no recibe entradas: el stick izquierdo vuela en la "
                                 "dirección de la vista y de lado, los gatillos arriba y abajo, el stick derecho "
                                 "gira, y cada pulsación de L o R divide a la mitad o duplica la velocidad. Con la "
                                 "vista fija, Link camina hacia donde apunta el stick izquierdo en la pantalla. "
                                 "Versiones 1.1.0 y 1.4.3 del juego.",
    [UI_MENU_FREECAM_PAD_V143] = "Solo las versiones 1.1.0 y 1.4.3 del juego",
    [UI_MENU_FREECAM_KEY] = "Tecla de cámara libre",
    [UI_MENU_FREECAM_KEY_DESC] = "Una tecla que pasa la vista por las mismas fases: se separa de Link y vuela, se "
                                 "queda quieta mientras sigues jugando con Link, y vuelve. Mientras vuela: W A S D "
                                 "vuelan en la dirección de la vista y de lado, las teclas asignadas a ZR y ZL (X y Z "
                                 "de forma predeterminada) arriba y abajo, el ratón y las flechas giran, y las teclas "
                                 "asignadas a L y R (Q y R) dividen a la mitad o duplican la velocidad. Versiones 1.1.0 y 1.4.3 "
                                 "del juego.",
    [UI_MENU_GAME_V143_ONLY] = "Solo la versión 1.4.3 del juego",
    [UI_SAGE_TULIN] = "Tureli",
    [UI_SAGE_RIJU] = "Riju",
    [UI_SAGE_YUNOBO] = "Yunobo",
    [UI_SAGE_SIDON] = "Sidon",
    [UI_SAGE_TITLE] = "PACTO DE LOS SABIOS",
    [UI_SAGE_SUBTITLE] = "CUATRO SABIOS · CUATRO VOTOS",
    [UI_SAGE_CHOOSE] = "Elige una dirección",
    [UI_SAGE_HINT] = "USA LA CRUCETA",
    [UI_SAGE_SELECTED] = "SELECCIÓN",
    [UI_SAGE_NO_VOW] = "Sin pacto",
    [UI_SAGE_LOCKED] = "Bloqueado",
    [UI_SAGE_DISMISSED] = "Ausente",
    [UI_SAGE_COOLDOWN] = "Recargando",
    [UI_SAGE_UNAVAILABLE] = "No disponible",
    [UI_SAGE_READY] = "Listo",
    [UI_SAGE_SECONDS] = "%.0f s",
    [UI_SAGE_DPAD] = "Cruceta",
    [UI_SAGE_CAST] = "Usar",
    [UI_SAGE_BACK] = "Volver",
    [UI_ACH_S_SAGE_WIND] = "Sabio del viento",
    [UI_ACH_S_SAGE_LIGHTNING] = "Sabia del trueno",
    [UI_ACH_S_SAGE_FIRE] = "Sabio del fuego",
    [UI_ACH_S_SAGE_WATER] = "Sabio del agua",
    [UI_MENU_SAGE_COVENANT] = "Rueda de los sabios",
    [UI_MENU_SAGE_COVENANT_DESC] = "Mantén pulsado L, elige la casilla superior izquierda y suelta L. Usa la cruceta para activar un poder o B para cancelar. El botón menos abre el mapa.",
    [UI_MENU_SAGE_PROMPT] = "Avisos cerca de los sabios",
    [UI_MENU_SAGE_PROMPT_LOCKED] = "Activa la rueda de sabios para desactivar las interacciones cercanas con A.",
    [UI_MENU_SAGE_PROMPT_DESC] = "Mostrar el botón A al acercarte a los sabios. Los avisos al planear y al viajar en vehículos se mantienen activos.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Jugabilidad",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Ajustes de jugabilidad",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Controles con la rueda del ratón para el giro y la distancia de la "
                                             "Ultramano, el cambio de objetos y armas, y un zoom suave del mapa.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Giro de Ultramano con rueda",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Gira directamente con la rueda del ratón los objetos sujetos con la "
                                               "Ultramano.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Ultramano: eje de giro con C",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "Mantén C mientras usas la rueda para girar los objetos sujetos "
                                               "alrededor del eje alternativo.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Sensibilidad de giro de Ultramano",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "Lo rápido que la rueda del ratón gira los objetos sujetos.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Distancia de Ultramano con rueda",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Clic derecho + rueda del ratón acerca o aleja los objetos sujetos.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Sensibilidad de distancia de Ultramano",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "Lo rápido que la rueda del ratón cambia la distancia del objeto.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Elegir arma con la rueda",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Usa la rueda del ratón mientras exploras libremente para cambiar de arma. "
                                           "Confirma con E.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Sensibilidad de rueda de armas",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Pasos de la rueda necesarios para pasar a la siguiente arma.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Rueda en el menú rápido",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Usa la rueda del ratón para recorrer los objetos mientras un menú de "
                                         "selección rápida está abierto.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Sensibilidad de rueda del menú rápido",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Pasos de la rueda necesarios para avanzar entre los objetos de los "
                                               "menús de selección rápida.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Navegación A / D en menú rápido",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Pulsa A / D para moverte a la izquierda y a la derecha en los menús de "
                                      "selección rápida.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Zoom suave del mapa",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Zoom suave con inercia en el mapa de la tableta Sheikah usando la rueda del "
                                       "ratón.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Sensibilidad de zoom del mapa",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "Lo rápido que la rueda del ratón amplía o reduce el mapa.",
    [UI_MENU_STICK_SENS] = "Velocidad de cámara con stick",
    [UI_MENU_STICK_SENS_DESC] = "Multiplica la velocidad de cámara del stick derecho del juego, velocidad máxima "
                                "incluida, en cada una de las cinco sensibilidades de cámara del juego. El ratón "
                                "conserva su propio ajuste.",
    [UI_BINDS_HELP] = "Selecciona una celda y pulsa A o Intro, y luego la tecla, el botón del ratón o el botón del "
                      "mando. Supr o X vacía una celda. Una tecla ya en uso se mueve aquí; un botón del mando se "
                      "intercambia con el que sustituye.",
    [UI_BINDS_COL_KEY1] = "Tecla 1",
    [UI_BINDS_COL_KEY2] = "Tecla 2",
    [UI_BINDS_COL_PAD] = "Mando",
    [UI_BINDS_GROUP_BUTTONS] = "Botones",
    [UI_BINDS_GROUP_MOVE] = "Movimiento",
    [UI_BINDS_GROUP_CAMERA] = "Cámara",
    [UI_BINDS_PRESS_KEY] = "Pulsa una tecla o un botón del ratón para %s",
    [UI_BINDS_PRESS_PAD] = "Pulsa un botón del mando para %s",
    [UI_BINDS_CANCEL_HINT] = "Esc cancela, o espera %d s",
    [UI_BINDS_TAKEN] = "%s se quitó de %s",
    [UI_BINDS_SWAPPED] = "%s intercambiado con %s",
    [UI_BINDS_RESET] = "Restablecer todos los botones",
    [UI_BINDS_RESET_DESC] = "Vuelve a las teclas y botones del mando predeterminados. La distribución de botones de "
                            "arriba vuelve a aplicarse: los botones del mando reasignados se quedan donde los pusiste "
                            "hasta este restablecimiento.",
    [UI_BIND_A] = "A",
    [UI_BIND_B] = "B",
    [UI_BIND_X] = "X",
    [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Pulsar stick izquierdo",
    [UI_BIND_RCLICK] = "Pulsar stick derecho",
    [UI_BIND_L] = "L",
    [UI_BIND_R] = "R",
    [UI_BIND_ZL] = "ZL",
    [UI_BIND_ZR] = "ZR",
    [UI_BIND_PLUS] = "Más",
    [UI_BIND_MINUS] = "Menos",
    [UI_BIND_LEFT] = "Cruceta izquierda",
    [UI_BIND_UP] = "Cruceta arriba",
    [UI_BIND_RIGHT] = "Cruceta derecha",
    [UI_BIND_DOWN] = "Cruceta abajo",
    [UI_BIND_LSTICK_LEFT] = "Moverse a la izquierda",
    [UI_BIND_LSTICK_UP] = "Avanzar",
    [UI_BIND_LSTICK_RIGHT] = "Moverse a la derecha",
    [UI_BIND_LSTICK_DOWN] = "Retroceder",
    [UI_BIND_RSTICK_LEFT] = "Cámara a la izquierda",
    [UI_BIND_RSTICK_UP] = "Cámara arriba",
    [UI_BIND_RSTICK_RIGHT] = "Cámara a la derecha",
    [UI_BIND_RSTICK_DOWN] = "Cámara abajo",
    [UI_BIND_DESC_A] = "Interactuar, recoger, hablar.",
    [UI_BIND_DESC_B] = "Correr, cancelar, volver.",
    [UI_BIND_DESC_X] = "Saltar.",
    [UI_BIND_DESC_Y] = "Atacar.",
    [UI_BIND_DESC_LCLICK] = "Agacharse.",
    [UI_BIND_DESC_RCLICK] = "Vista en primera persona.",
    [UI_BIND_DESC_L] = "Habilidades.",
    [UI_BIND_DESC_R] = "Lanzar un arma.",
    [UI_BIND_DESC_ZL] = "Escudo, fijar objetivo.",
    [UI_BIND_DESC_ZR] = "Arco.",
    [UI_BIND_DESC_PLUS] = "Menú, inventario.",
    [UI_BIND_DESC_MINUS] = "Mapa.",
    [UI_BIND_DESC_DPAD] = "Selección rápida.",
    [UI_BIND_DESC_MOVE] = "Mueve a Link como el stick izquierdo. El stick izquierdo del mando también funciona "
                          "siempre.",
    [UI_BIND_DESC_CAMERA] = "Gira la cámara como el stick derecho. El ratón y el stick derecho del mando también "
                            "funcionan siempre.",
    [UI_BIND_SHAKE] = "Agitar el stick de cámara",
    [UI_BIND_DESC_SHAKE] = "Mueve el stick derecho a izquierda y derecha para el juego: separa una pieza unida de lo "
                           "que sujeta la Ultramano. Mantener pulsada la tecla sigue agitando.",
    [UI_KEY_SPACE] = "Espacio",
    [UI_KEY_TAB] = "Tab",
    [UI_KEY_LSHIFT] = "Mayús izq.",
    [UI_KEY_LCTRL] = "Ctrl izq.",
    [UI_KEY_UP] = "Flecha arriba",
    [UI_KEY_DOWN] = "Flecha abajo",
    [UI_KEY_LEFT] = "Flecha izquierda",
    [UI_KEY_RIGHT] = "Flecha derecha",
    [UI_KEY_MOUSE_L] = "Botón izquierdo",
    [UI_KEY_MOUSE_R] = "Botón derecho",
    [UI_KEY_MOUSE_M] = "Botón central",
    [UI_KEY_MOUSE_X1] = "Ratón 4",
    [UI_KEY_MOUSE_X2] = "Ratón 5",
    [UI_KEY_ENTER] = "Intro",
    [UI_KEY_BACKSPACE] = "Retroceso",
    [UI_KEY_RSHIFT] = "Mayús der.",
    [UI_KEY_RCTRL] = "Ctrl der.",
    [UI_KEY_LALT] = "Alt",
    [UI_KEY_CAPSLOCK] = "Bloq Mayús",
    [UI_KEY_INSERT] = "Insert",
    [UI_KEY_DELETE] = "Supr",
    [UI_KEY_HOME] = "Inicio",
    [UI_KEY_END] = "Fin",
    [UI_KEY_PAGEUP] = "Re Pág",
    [UI_KEY_PAGEDOWN] = "Av Pág",
    [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Botón inferior",
    [UI_PAD_EAST] = "Botón derecho",
    [UI_PAD_WEST] = "Botón izquierdo",
    [UI_PAD_NORTH] = "Botón superior",
    [UI_PAD_LSTICK] = "Stick izquierdo",
    [UI_PAD_RSTICK] = "Stick derecho",
    [UI_PAD_L] = "Botón superior izquierdo",
    [UI_PAD_R] = "Botón superior derecho",
    [UI_PAD_START] = "Start",
    [UI_PAD_BACK] = "Atrás",
    [UI_PAD_DPAD_LEFT] = "Cruceta izquierda",
    [UI_PAD_DPAD_UP] = "Cruceta arriba",
    [UI_PAD_DPAD_RIGHT] = "Cruceta derecha",
    [UI_PAD_DPAD_DOWN] = "Cruceta abajo",
    [UI_PAD_ZL] = "Gatillo izquierdo",
    [UI_PAD_ZR] = "Gatillo derecho",
    [UI_PAD_LPADDLE1] = "Botón trasero izquierdo",
    [UI_PAD_RPADDLE1] = "Botón trasero derecho",
    [UI_PAD_LPADDLE2] = "Botón trasero izquierdo 2",
    [UI_PAD_RPADDLE2] = "Botón trasero derecho 2",
    [UI_PAD_TOUCHPAD] = "Pulsar panel táctil",
    [UI_PAD_CROSS] = "Cruz",
    [UI_PAD_CIRCLE] = "Círculo",
    [UI_PAD_SQUARE] = "Cuadrado",
    [UI_PAD_TRIANGLE] = "Triángulo",
    [UI_MENU_AMIIBO_DIR] = "Carpeta de amiibo",
    [UI_MENU_AMIIBO_OPEN] = "Abrir",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Carpeta predeterminada",
    [UI_MENU_AMIIBO_REFRESH] = "Actualizar",
    [UI_MENU_AMIIBO_PICK] = "Volcados de amiibo (archivos .bin o .nfc de 540 bytes):",
    [UI_MENU_AMIIBO_NO_DIR] = "No se puede abrir la carpeta %s",
    [UI_MENU_AMIIBO_READER] = "Lector NFC",
    [UI_MENU_AMIIBO_STATE] = "Lector:",
    [UI_MENU_AMIIBO_STATE_IDLE] = "listo",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "el juego espera un amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "amiibo en el lector",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "el juego está leyendo el amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "desactivado",
    [UI_MENU_AMIIBO_FILE] = "Archivo elegido:",
    [UI_MENU_AMIIBO_NO_FILE] = "(ningún archivo elegido)",
    [UI_MENU_AMIIBO_TAP] = "Acercar el amiibo",
    [UI_MENU_AMIIBO_REMOVE] = "Retirar el amiibo",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Retirar el amiibo solo tras acercarlo",
    [UI_MENU_AMIIBO_HOLD] = "Tiempo en el lector",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo en el lector:",
    [UI_MENU_AMIIBO_NO_TAG] = "No hay ningún amiibo en el lector.",
    [UI_MENU_AMIIBO_TAG_FILE] = "Archivo: %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Personaje %s, serie %02x, número %04x, tipo %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID: %s",
    [UI_MENU_AMIIBO_READY] = "Listo",
    [UI_MENU_AMIIBO_TAPPED] = "Acercado: %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "No es un volcado de amiibo (NTAG215 de 540 bytes): %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo retirado",
    [UI_MENU_AMIIBO_STATUS] = "Estado: %s",
    [UI_MENU_MENU_LANG] = "Idioma del menú",
    [UI_MENU_MENU_LANG_DESC] = "Idioma de este menú y del indicador de rendimiento.",
    [UI_MENU_MENU_LANG_AUTO] = "Automático (según Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Muestra \"Jugando a TotK Recomp\" con el tiempo de juego en tu estado de Discord "
                                 "mientras el juego está abierto. discord_app_id y discord_image en totk.ini eligen "
                                 "la aplicación.",
    [UI_MENU_GROUP_COMPANION] = "Aplicaciones complementarias", [UI_MENU_CONTROL] = "Conexión para apps de mapas",
    [UI_MENU_CONTROL_DESC] = "Permite que un mapa u otra aplicación de este PC siga a Link: puede leer dónde está y hacia dónde "
                             "mira. Solo pueden conectarse programas de este PC, y no pueden cambiar nada en el juego. Otro "
                             "puerto: control en totk.ini.",
    [UI_MENU_CONTROL_ON] = "Sí, puerto %s", [UI_MENU_CONTROL_LISTENING] = "a la escucha",
    [UI_MENU_CONTROL_BUSY] = "puerto en uso",
    [UI_MENU_ADV_WARNING] = "Estos ajustes son para pruebas y resolución de problemas. Cámbialos solo si sabes por "
                            "qué.",
    [UI_MENU_GROUP_SCHED] = "Planificación",
    [UI_MENU_GROUP_SHADERS] = "Shaders y pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Texturas y memoria",
    [UI_MENU_GROUP_FIXES] = "Correcciones de renderizado",
    [UI_MENU_GROUP_VULKAN] = "Vulkan",
    [UI_MENU_GROUP_DIAG] = "Diagnóstico",
    [UI_MENU_ASYNC_PREEMPT] = "Apropiación de núcleos virtuales",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Permite que un hilo del juego interrumpa a otro en el mismo núcleo virtual.",
    [UI_MENU_PREEMPT_OFF] = "No",
    [UI_MENU_PREEMPT_ON] = "Sí",
    [UI_MENU_PREEMPT_INHERIT] = "Solo herencia",
    [UI_MENU_REPLAY_ASYNC] = "Preparación de fotogramas GPU en su propio hilo",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Prepara los fotogramas para la GPU en un hilo aparte en lugar del hilo del juego. "
                                  "Añade hasta un fotograma de latencia.",
    [UI_MENU_REPLAY_WORKERS] = "Hilos de preparación GPU",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Registra los fotogramas grandes para la GPU en varios hilos a la vez. Ayuda "
                                    "cuando la CPU limita los fotogramas por segundo; requiere 8 procesadores lógicos "
                                    "o más. No: registra en un solo hilo.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "ahora: %s",
    [UI_MENU_TIMER_1MS] = "Temporizador de Windows de 1 ms",
    [UI_MENU_TIMER_1MS_DESC] = "Sube la resolución del temporizador del sistema a 1 ms para un ritmo de fotogramas "
                               "más estable.",
    [UI_MENU_SYNC_AHEAD] = "Un fotograma por delante de la GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "El juego prepara el siguiente fotograma mientras la tarjeta gráfica aún dibuja el anterior. Más fotogramas por segundo, un fotograma más de retraso de entrada.",
    [UI_MENU_HOST_CHECKPOINT] = "Cesión rápida del núcleo",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "Un hilo del juego cede su núcleo virtual a uno más importante en cuanto sale del código del port, no en su siguiente llamada al sistema.",
    [UI_MENU_PIPE_WAIT] = "Gestión de draws en espera",
    [UI_MENU_PIPE_WAIT_DESC] = "Predeterminado mantiene la planificación actual con un worker reservado para draws en "
                               "espera; Antiguo (draw) usa la planificación anterior.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Predeterminado",
    [UI_MENU_PIPE_WAIT_DRAW] = "Antiguo (draw)",
    [UI_MENU_PIPE_SKIP] = "Draws omitidos mientras se crea un pipeline",
    [UI_MENU_PIPE_SKIP_DESC] = "Qué draws se descartan en lugar de esperar a su pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Estricto",
    [UI_MENU_PIPE_SKIP_ANY] = "Cualquiera",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Pasadas a pantalla completa",
    [UI_MENU_LIB_PREBUILD] = "Precompilación de bibliotecas de etapas",
    [UI_MENU_LIB_PREBUILD_DESC] = "Compila de antemano en segundo plano las bibliotecas de etapas de shaders.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Hilos de precompilación de bibliotecas",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Hilos usados para la precompilación; Automático elige un número según tu "
                                          "CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Precompilación de pipelines",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Compila de antemano los pipelines conocidos.",
    [UI_MENU_PREWARM_XLATE] = "Precalentamiento del traductor",
    [UI_MENU_PREWARM_XLATE_DESC] = "Hilos que traducen los shaders conocidos al iniciar; Automático usa la mitad de "
                                   "los hilos de la CPU, 16 como máximo.",
    [UI_MENU_GPL] = "Biblioteca de pipelines gráficos",
    [UI_MENU_GPL_DESC] = "Usa la extensión de bibliotecas de pipelines de Vulkan; desactívala si tu controlador falla "
                         "con ella.",
    [UI_MENU_MOUSE_STRIP_VERTICAL] = "Ratón vertical en listas rápidas",
    [UI_MENU_MOUSE_STRIP_VERTICAL_DESC] = "Con el modo de ratón directo, mover el ratón en vertical envía pasos arriba y abajo en el stick derecho en las listas de la cruceta (para mods 2D como Material Columns). Solo avanza el eje dominante cada vez.",
    [UI_MENU_ASTC] = "Descodificación de texturas ASTC",
    [UI_MENU_ASTC_DESC] = "Dónde se descodifican las texturas comprimidas ASTC.",
    [UI_MENU_ASTC_AUTO] = "Automático",
    [UI_MENU_ASTC_GPU] = "Shader de GPU",
    [UI_MENU_ASTC_NATIVE] = "Nativo",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "Modo de memoria GPU",
    [UI_MENU_MEMORY_DESC] = "Cómo se comparte la memoria del juego con la GPU.",
    [UI_MENU_MEMORY_AUTO] = "Automático",
    [UI_MENU_MEMORY_IMPORT] = "Importar",
    [UI_MENU_MEMORY_MIRROR] = "Espejo",
    [UI_MENU_MEMORY_VERIFY] = "Verificar",
    [UI_MENU_TEX_ALIAS] = "Alias de texturas",
    [UI_MENU_TEX_ALIAS_DESC] = "Una textura nueva creada sobre la memoria de una textura viva empieza con ese "
                               "contenido en lugar de vacía.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Límite de memoria de texturas",
    [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Porcentaje de memoria de vídeo por encima del cual se descartan las texturas "
                                       "que el juego liberó (vuelven del almacenamiento cuando se usan de nuevo). 0 "
                                       "las conserva.",
    [UI_MENU_ASTC_BC] = "Comprimir ASTC a BC3",
    [UI_MENU_ASTC_BC_DESC] = "Con el descodificador de GPU: recodifica las texturas ASTC descodificadas a BC3, una "
                             "cuarta parte de la memoria de vídeo. Para GPU de 4 GB o menos; las texturas se ven algo "
                             "más pixeladas.",
    [UI_MENU_LOD_GUARD] = "Protección de LOD",
    [UI_MENU_LOD_GUARD_DESC] = "Evita que los objetos parpadeen en el lugar equivocado o que la lejanía se vea plana "
                               "durante un fotograma, esperando a que el juego termine de reescribir los datos de "
                               "nivel de detalle antes de que la GPU los lea.",
    [UI_MENU_FIX_C0] = "Corrección del búfer de constantes",
    [UI_MENU_FIX_C0_DESC] = "Rellena el banco de constantes c0 reservado al controlador (tamaños de almacenamiento, "
                            "tamaño de dispatch, tamaño de punto, instancia base) en lugar de leer ceros.",
    [UI_MENU_FIX_ZERO] = "Poner a cero la memoria GPU nueva",
    [UI_MENU_FIX_ZERO_DESC] = "Los nuevos bloques de memoria GPU empiezan llenos de ceros, como la memoria de Switch.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Partículas tras DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "Con DLAA, el polvo y otras partículas se dibujan sobre la imagen que DLSS ya "
                                        "ha suavizado, como las dibuja el juego sin DLSS: las partículas pequeñas en "
                                        "la niebla (santuarios) ya no desaparecen ni dejan estelas. La niebla y las "
                                        "nubes siguen pasando por DLSS, así que los bordes lejanos contra el cielo "
                                        "quedan limpios. No: DLSS también procesa las partículas, como antes. Solo en "
                                        "el modo DLAA; los modos DLSS con escalado siempre los procesan. Se aplica al "
                                        "momento.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Exposición fija de DLSS",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS toma el brillo de la imagen del juego tal cual en lugar de estimar la "
                                         "exposición en cada fotograma: en escenas oscuras (el Subsuelo) las grandes "
                                         "zonas con niebla ya no se oscurecen ni se aclaran durante un fotograma "
                                         "mientras se mueve la cámara. No: DLSS estima la exposición por sí mismo, "
                                         "como antes. Se aplica al momento.",
    [UI_MENU_BIND_SKIP] = "Omitir enlaces repetidos",
    [UI_MENU_BIND_SKIP_DESC] = "Optimización: omite los enlaces que no cambiaron.",
    [UI_MENU_SHADER_MEMO] = "Memoria de shaders",
    [UI_MENU_SHADER_MEMO_DESC] = "Optimización: recuerda las búsquedas de shaders.",
    [UI_MENU_PIPE_MEMO] = "Memoria de pipelines",
    [UI_MENU_PIPE_MEMO_DESC] = "Optimización: reutiliza el pipeline del draw anterior cuando su estado se repite.",
    [UI_MENU_TEX_MEMO] = "Memoria de enlaces de texturas",
    [UI_MENU_TEX_MEMO_DESC] = "Optimización: recuerda los descriptores de texturas entre draws.",
    [UI_MENU_DESC_TEMPLATE] = "Plantillas de descriptores",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Optimización: actualiza los descriptores en bloque.",
    [UI_MENU_PUSH_SKIP] = "Omitir push constants repetidas",
    [UI_MENU_PUSH_SKIP_DESC] = "Optimización: omite las push constants que no cambiaron.",
    [UI_MENU_SPLIT_DRAWS] = "Envío anticipado a la GPU",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Envía el trabajo de GPU por partes cada N draws entre pasadas para que la GPU "
                                 "empiece antes; 0 lo desactiva.",
    [UI_MENU_VK_VALIDATION] = "Capa de validación",
    [UI_MENU_VK_VALIDATION_DESC] = "Comprueba cada llamada a Vulkan y ralentiza mucho el juego.",
    [UI_MENU_VK_VALIDATION_MISSING] = "La capa de validación no está instalada.",
    [UI_MENU_VK_DYN_VERTEX] = "Estado de vértices dinámico",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Fuerza la entrada de vértices dinámica activada o desactivada; el valor "
                                   "predeterminado depende de la GPU.",
    [UI_MENU_VK_DYN_A2C] = "Alpha to coverage dinámico",
    [UI_MENU_VK_DYN_A2C_DESC] = "Fuerza el alpha to coverage dinámico activado o desactivado. Predeterminado: "
                                "desactivado con el controlador de AMD para RDNA 2 y anteriores, que con él dibuja a "
                                "los personajes en negro; activado en los demás.",
    [UI_MENU_VK_SUBGROUP_PIN] = "Fijar tamaño de subgrupo",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Fija el tamaño de subgrupo de los shaders.",
    [UI_MENU_STARTUP_MONITOR] = "Monitor inicial",
    [UI_MENU_STARTUP_MONITOR_DESC] = "Monitor en el que se abre la ventana del juego (requiere reiniciar). Automático deja que el sistema decida; 1 es la pantalla principal y 2 o más son las demás según el orden del sistema. Si el monitor elegido está desconectado, vuelve a Automático.",
    [UI_MENU_STARTUP_MONITOR_AUTO] = "Automático",
    [UI_MENU_UPSCALER_FXAA] = "FXAA antes del reescalador",
    [UI_MENU_UPSCALER_FXAA_DESC] = "Mantiene el FXAA de escena del juego antes de DLSS o FSR por debajo de la resolución nativa. Desactivado (por defecto) lo omite para una imagen más nítida. Se aplica al instante.",
    [UI_MENU_FSR3_CHAR_MASK] = "Máscara de personajes FSR 3.1",
    [UI_MENU_FSR3_CHAR_MASK_DESC] = "Intensidad de la máscara reactiva de personajes (0–100%, 0 = desactivado). Prueba 35–65% si los personajes en movimiento dejan estelas. Valores altos pueden hacer parpadear bordes finos. Solo FSR 3.1; se aplica al instante.",
    [UI_MENU_DLSS_LOD_BIAS] = "Sesgo LOD de texturas DLSS",
    [UI_MENU_DLSS_LOD_BIAS_DESC] = "Sesgo extra de mip LOD para DLSS por debajo de la resolución nativa (-1.0 más nítido, 0.0 más suave). Súbelo hacia 0 si los patrones finos parpadean. Se aplica al instante.",
    [UI_MENU_MOUSE_AIM_SCALE] = "Sensibilidad al apuntar con arco",
    [UI_MENU_MOUSE_AIM_SCALE_DESC] = "Multiplicador de la velocidad de cámara con ratón directo al tensar el arco (0.1–3.0, juego 1.4.3). Se aplica al instante.",
    [UI_MENU_SHADOW_CASCADE_BLEND] = "Mezcla de cascadas de sombra",
    [UI_MENU_SHADOW_CASCADE_BLEND_DESC] = "Mezcla los dos primeros mapas de sombras del sol en 1 m para suavizar la banda oscura bajo los árboles. Experimental; requiere reiniciar.",
    [UI_MENU_RESTBL_CACHE] = "Caché de tabla de recursos",
    [UI_MENU_RESTBL_CACHE_DESC] = "Reutiliza la tabla RESTBL combinada entre inicios cuando los archivos de mods no han cambiado, acelerando el arranque con mods. Requiere reiniciar.",
    [UI_MENU_TRACE] = "Registro de rendimiento",
    [UI_MENU_TRACE_DESC] = "Escribe los tiempos de fotograma en un archivo.",
    [UI_MENU_FLIGHT] = "Caja negra",
    [UI_MENU_FLIGHT_DESC] = "Guarda un historial corto y lo escribe cuando un fotograma se congela.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Umbral de congelación (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Tiempo de fotograma que cuenta como congelación.",
    [UI_MENU_PASS_CRUMBS] = "Marcas de pasadas GPU",
    [UI_MENU_PASS_CRUMBS_DESC] = "Tras un fallo de la GPU, el registro indica la pasada de renderizado que se estaba "
                                 "ejecutando. Automático: solo AMD. Sí: también NVIDIA, con un pequeño coste.",
    [UI_MENU_INPUT_RECORD] = "Grabación de entradas",
    [UI_MENU_INPUT_RECORD_DESC] = "Escribe tus entradas en un archivo para informes de errores.",
    [UI_MENU_OPEN_LOG] = "Abrir carpeta de registros",
    [UI_MENU_OPEN_LOG_DESC] = "Muestra la carpeta con los archivos de registro.",
    [UI_MENU_COPY_INFO] = "Copiar información del sistema",
    [UI_MENU_COPY_INFO_DESC] = "Copia la GPU, el controlador, la CPU, la RAM y los ajustes cambiados al portapapeles.",
    [UI_MENU_COPY_INFO_DONE] = "Copiado",
    [UI_MENU_ACTION_FAILED] = "no funcionó",
    [UI_MENU_RESET] = "Restablecer todos los ajustes",
    [UI_MENU_RESET_DESC] = "Se aplica a todas las pestañas.",
    [UI_MENU_RESET_CONFIRM] = "¿Restablecer todos los ajustes a sus valores predeterminados?",
    [UI_MENU_RESET_YES] = "Restablecer",
    [UI_MENU_RESET_NO] = "Cancelar",
    [UI_MENU_OV_FPS] = "%.0f FPS",
    [UI_MENU_OV_FRAME_MS] = "%.1f ms",
    [UI_MENU_OV_GAME_PCT] = "juego %.0f%%",
    [UI_MENU_OV_MAX_MS] = "máx. %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "FPS",
    [UI_MENU_OV_FRAME_LABEL] = "Fotograma",
    [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% mín. %.0f",
    [UI_MENU_OV_LOW01] = "0.1%% mín. %.0f",
    [UI_MENU_OV_GPU] = "GPU",
    [UI_MENU_OV_CPU] = "CPU",
    [UI_MENU_OV_RAM] = "RAM",
    [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperatura",
    [UI_MENU_OV_POWER] = "Consumo",
    [UI_MENU_OV_CLOCK] = "Frecuencia",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "Preparación de fotogramas GPU",
    [UI_MENU_OV_GPU_TIME] = "GPU ocupada por fotograma",
    [UI_MENU_OV_PIPE_WAIT] = "Esperas de pipelines",
    [UI_MENU_OV_SHADER_WAIT] = "Esperas de shaders",
    [UI_MENU_OV_TEX_UPLOADS] = "Subidas de texturas",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%",
    [UI_MENU_OV_FMT_TEMP] = "%.0f °C",
    [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz",
    [UI_MENU_OV_FMT_GB] = "%.1f GB",
    [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "juego %.1f GB",
    [UI_MENU_OV_FMT_MS] = "%.2f ms",
    [UI_MENU_OV_PER_FRAME] = "%.1f por fotograma",
    [UI_MENU_OV_WINDOW] = "Ventana",
    [UI_MENU_OV_OUTPUT] = "Imagen del juego",
    [UI_MENU_OV_SCENE] = "Escena 3D",
    [UI_MENU_OV_UPSCALER] = "Escalador 3D",
    [UI_MENU_OV_SCALING] = "Escalado",
    [UI_MENU_OV_LIMIT] = "Límite de fotogramas",
    [UI_MENU_OV_PRESENT] = "Presentación",
    [UI_MENU_OV_SHOWN] = "Mostrados",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u",
    [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, nitidez %d%%",
    [UI_MENU_OV_SCALE_NONE] = "ninguno (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilineal",
    [UI_MENU_OV_SCALE_DOWN] = "bilineal (FSR solo amplía)",
    [UI_MENU_TAB_CHEATS] = "Trucos",
    [UI_MENU_CHEATS_NONE] = "No hay trucos para esta versión del juego. Los trucos de un mod son un archivo de trucos "
                            "de Atmosphère en su carpeta cheats, con el nombre de la build del juego: "
                            "mods\\<mod>\\cheats\\%s. Reinicia el juego para leerlos. Para los trucos que cambian el "
                            "código del juego, el juego se reconstruye al iniciar (unos minutos).",
    [UI_MENU_CHEATS_MOD] = "%s: %d trucos",
    [UI_MENU_CHEAT_CODE_DESC] = "Cambia el código del juego. Se activa al momento.",
    [UI_MENU_CHEAT_KEY_DESC] = "Cambia el código del juego mientras mantienes %s. Se activa al momento.",
    [UI_MENU_CHEAT_DATA_DESC] = "Escribe en la memoria del juego en cada fotograma mientras está activado.",
    [UI_MENU_CHEAT_MASTER] = "siempre activo",
    [UI_MENU_CHEAT_MASTER_DESC] = "El código maestro del archivo: siempre está activo.",
    [UI_MENU_CHEAT_RESTORE] = "no hace falta",
    [UI_MENU_CHEAT_RESTORE_DESC] = "Solo vuelve a escribir el código original del juego. Desactivar un truco ya lo "
                                   "hace.",
    [UI_MENU_CHEAT_REBUILD] = "tras la reconstrucción",
    [UI_MENU_CHEAT_REBUILD_DESC] = "Este truco cambia el código del juego y es nuevo o se editó desde que se "
                                   "construyó el juego. El juego lo incorpora en el próximo inicio (unos minutos), o "
                                   "usa Reconstruir el juego ahora.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "no compatible",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "Este truco no se puede usar con esta versión del juego:",
    [UI_MENU_CHEATS_REBUILD] = "Reconstruir el juego ahora",
    [UI_MENU_CHEATS_REBUILD_DESC] = "Algunos trucos cambian el código del juego y no están incorporados: son nuevos o "
                                    "se editaron, o su última reconstrucción falló o se canceló. Cierra el juego; el "
                                    "instalador los incorpora (unos minutos) y vuelve a iniciar el juego. Se pierde "
                                    "el progreso desde tu último guardado.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "Este mod parchea el código del juego (exefs) de una forma que el port no "
                                       "puede aplicar, así que todo el mod queda desactivado. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Sus parches de código (exefs) son para otra versión del juego.",
    [UI_MENU_MODS_EXEFS_ON] = "Parches de código en uso: %d archivos.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Parches de código en uso: %d archivos. Sustituyen al parche propio del port "
                                      "%s, que queda desactivado mientras este mod esté activo.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Su propio código de juego (%s) no se carga: se usa el resto del mod. Desactiva el "
                                  "mod si el juego se comporta mal con él.",
    [UI_MENU_MODS_PLUGIN_ON] = "Su plugin funciona: %d enganches en el código del juego.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Su plugin %s no puede funcionar en el port: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "Todo el mod queda desactivado. Su interruptor \"Usar ... sin su código\" de "
                                      "abajo usa el resto.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Su plugin queda desactivado esta vez: se inició de forma distinta que en la "
                                "reconstrucción (%s). El juego lo reconstruye en el próximo inicio.",
    [UI_MENU_MODS_WITHOUT_CODE] = "Usar %s sin su código",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "El mod de arriba trae código que el port no puede ejecutar: su propio código "
                                       "de juego (un plugin subsdk o un main sustituido) o parches de código (exefs) "
                                       "que el port no puede aplicar. No: todo el mod queda desactivado. Sí: ese "
                                       "código se omite y se usa el resto del mod: sus archivos RomFS, sus trucos y "
                                       "los parches de código que funcionan. Sus archivos pueden contar con el código "
                                       "que falta; vuelve a desactivarlo si el juego se comporta mal. Se aplica en el "
                                       "próximo inicio.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "Activado para todos los mods: mods_without_code = 1 en totk.ini.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u de sus archivos de parches de código (exefs) no se pueden aplicar y se omiten: "
                                   "se usa el resto del mod. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u de sus archivos sustituyen a los de %s, que está más abajo en la lista.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u bytes de sus cambios en los datos del juego vienen de %s, que está más "
                                     "arriba en la lista.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u bytes de sus cambios en los datos del juego sustituyen a los de %s, que está "
                                    "más abajo en la lista.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u de sus puntos de parche de código quedan anulados por %s, que está más "
                                     "arriba en la lista.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "Anula %u puntos de parche de código de %s, que está más abajo en la lista.",
    // The loading window (loadwin_win.c)
    [UI_LW_STAGE_START] = "Preparando",
    [UI_LW_STAGE_GPU] = "Iniciando los gráficos",
    [UI_LW_STAGE_FILES] = "Preparando los archivos del juego",
    [UI_LW_STAGE_SHADERS] = "Cargando shaders",
    [UI_LW_STAGE_PIPELINES] = "Creando pipelines",
    [UI_LW_STAGE_GAME] = "Iniciando el juego",
    [UI_LW_FAILED] = "El juego se ha detenido",
    [UI_LW_FAILED_HINT] = "El registro de abajo indica el motivo. Cópialo para un informe de errores y luego cierra esta "
                          "ventana.",
    [UI_LW_VERSION] = "v%s · juego %s",
    [UI_LW_COUNT] = "%s de %s",
    [UI_LW_LEFT_ITEMS] = "quedan %s",
    [UI_LW_LEFT_SEC] = "quedan unos %d s",
    [UI_LW_LEFT_MIN] = "quedan unos %d min",
    [UI_LW_LEFT_FEW] = "quedan unos segundos",
    [UI_LW_ALSO] = "Además: %s",
    [UI_LW_GAME_SEC] = "El juego empieza en unos %d s",
    [UI_LW_GAME_MIN] = "El juego empieza en unos %d min",
    [UI_LW_GAME_SOON] = "El juego empieza en cualquier momento",
    [UI_LW_ELAPSED] = "Transcurrido %d:%02d",
    [UI_LW_DETAILS] = "Detalles",
    [UI_LW_HIDE] = "Ocultar detalles",
    [UI_LW_COPY] = "Copiar registro",
    [UI_LW_COPIED] = "Copiado",
    [UI_LW_CLOSE] = "Cerrar y salir del juego",
    [UI_LW_THOUSANDS] = ".",
    [UI_MENU_GROUP_WINDOW] = "Ventana y pantalla",
    [UI_MENU_GROUP_FRAMERATE] = "Tasa de fotogramas",
    [UI_MENU_GROUP_CAMERA] = "Cámara",
    [UI_MENU_GROUP_WORLD] = "Calidad del mundo y sombras",
    [UI_MENU_MONITOR_HINT] = "Tu pantalla: %d × %d",
    [UI_MENU_REFRESH_HINT] = "Tu pantalla funciona a %.0f Hz. Los límites que la dividen exactamente son más fluidos (o cualquiera con FreeSync / G-Sync).",
    [UI_MENU_RENDER_SIZE_HINT] = "Resolución actual de render 3D: %u × %u.",
    [UI_MENU_GROUP_SYSTEM] = "Idioma y sistema",
    [UI_MENU_GROUP_PORT_FEATURES] = "Funciones del port",
    [UI_MENU_GROUP_PROFILES_UPDATES] = "Perfiles y actualizaciones",
    [UI_MENU_GROUP_GAMEPAD] = "Mando",
    [UI_MENU_GROUP_KBM] = "Teclado y ratón",
    [UI_MENU_GROUP_HIGHFPS] = "Correcciones de altos FPS",
    [UI_MENU_SEARCH_HINT] = "Buscar ajustes, mods, trucos...",
    [UI_MENU_SEARCH_ALL] = "Todo",
    [UI_MENU_SEARCH_TAB] = "Sección",
    [UI_MENU_SEARCH_NONE] = "No se encontraron ajustes.",
    [UI_MENU_SEARCH_AMIIBO_JUMP] = "Abrir sección Amiibo",
    [UI_MENU_RESET_TAB] = "Restablecer sección",
    [UI_MENU_RESET_TAB_CONFIRM] = "¿Restablecer todos los ajustes de esta sección a sus valores predeterminados?",
    [UI_CONFIG_PLAY] = "Jugar",
    [UI_CONFIG_CLOSE] = "Cerrar",
    [UI_CONFIG_RETRY] = "Reintentar",
    [UI_CONFIG_DISCARD] = "Descartar cambios",
    [UI_MENU_MODS_TKMM_TIP] = "Consejo: se recomienda TKMM para combinar mods RomFS en conflicto.",
    [UI_MENU_MODS_TKMM_CONFLICT] = "Conflictos de RomFS detectados (%d pares). Gana el mod superior. Usa TKMM para combinarlos sin pérdidas.",
    [UI_MENU_MODS_ADD_ZIP] = "+ Desde .zip",
    [UI_MENU_MODS_ADD_FOLDER] = "+ Carpeta",
    [UI_MENU_MODS_REFRESH] = "Actualizar",
    [UI_MENU_MODS_DELETE] = "Eliminar",
    [UI_MENU_MODS_DELETE_CONFIRM] = "¿Eliminar el mod \"%s\" de la carpeta mods?",
    [UI_MENU_MODS_OVERWRITE_CONFIRM] = "¿Reemplazar las carpetas de mod existentes: %s?",
    [UI_MENU_MODS_INSTALLING] = "Instalando mod...",
    [UI_MENU_MODS_INSTALL_OK] = "%d mod(s) instalado(s).",
    [UI_MENU_MODS_INSTALL_RESTART] = "%d mod(s) instalado(s). Reinicia para aplicar.",
    [UI_MENU_MODS_ERR_ARCHIVE] = "Formato de archivo no compatible. Extrae o vuelve a comprimirlo como .zip.",
    [UI_MENU_MODS_ERR_TKMM] = "Parece un paquete TKMM/BCML. Combínalo y expórtalo con TKMM primero.",
    [UI_MENU_MODS_ERR_EMPTY] = "No se encontraron carpetas de mod (romfs, exefs o cheats).",
    [UI_MENU_MODS_ERR_UNSAFE] = "El archivo contiene rutas inseguras o supera los límites.",
    [UI_MENU_MODS_ERR_FAILED] = "No se pudo instalar el mod.",
    [UI_MENU_MODS_MOVE_LOCKED] = "Reordenar está desactivado durante la búsqueda.",
    [UI_MENU_SEARCH_TITLE] = "Buscar",
    [UI_MENU_OSK_SPACE] = "Espacio",
    [UI_MENU_OSK_DELETE] = "Borrar",
    [UI_MENU_OSK_CLEAR] = "Limpiar",
    [UI_MENU_OSK_CANCEL] = "Cancelar",
    [UI_MENU_OSK_OK] = "Aceptar",
    [UI_MENU_OSK_HINT] = "%s: escribir   %s: borrar   %s: aceptar",
    [UI_MENU_PAD_HINT] = "%s/%s: Sección   %s: Buscar   %s: Todo/Sección",
    [UI_MENU_CHEATS_ADD_TXT] = "+ Cargar .txt",
    [UI_MENU_CHEATS_INSTALL_OK] = "Truco añadido en mods/%s. Reinicia para aplicar.",
    [UI_MENU_MODS_ADD] = "+ Añadir mod",
    [UI_MENU_MODS_GAMEBANANA] = "GameBanana",
    [UI_MENU_MODS_GAMEBANANA_DESC] = "Explorar mods de Tears of the Kingdom en GameBanana (navegador).",
    [UI_MENU_MODS_TKMM] = "TKMM",
    [UI_MENU_MODS_TKMM_DESC] = "Tears of the Kingdom Mod Manager para fusionar mods RomFS (navegador).",
    [UI_MENU_GROUP_MODS_ADV] = "Mods y código",
    [UI_MENU_MODS_REBUILD] = "Recompilación auto de mods",
    [UI_MENU_MODS_REBUILD_DESC] = "Abrir automáticamente la recompilación cuando cambien mods o trucos de código.",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL] = "Desactivar código en mods",
    [UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC] = "Omitir parches ExeFS y plugins en todos los mods (solo RomFS).",
    [UI_MENU_TEX_HEAP_EXTRA] = "Memoria extra de texturas",
    [UI_MENU_TEX_HEAP_EXTRA_DESC] = "Memoria extra reservada para paquetes de texturas HD (MiB).",
    [UI_MENU_AUDIO_PREFILL] = "Búfer de audio",
    [UI_MENU_AUDIO_PREFILL_DESC] = "Relleno inicial del búfer de audio en milisegundos.",
    [UI_MENU_PAD_BACKGROUND] = "Mando sin foco",
    [UI_MENU_PAD_BACKGROUND_DESC] = "Leer el mando aunque otra ventana tenga el foco. Auto se desactiva en Steam.",
    [UI_MENU_PCORE] = "Preferir núcleos P",
    [UI_MENU_PCORE_DESC] = "Mantener los hilos principales en núcleos de rendimiento en CPU híbridas.",
    [UI_MENU_CONSOLE] = "Mostrar consola",
    [UI_MENU_CONSOLE_DESC] = "Mostrar la ventana de consola en Windows en lugar de la de carga.",
    [UI_MENU_ADDR_REPORT] = "Mapa de direcciones GPU",
    [UI_MENU_ADDR_REPORT_DESC] = "Rastrear direcciones GPU para diagnosticar fallos device lost (-4).",
    [UI_LW_REPORT] = "Guardar informe (.zip)",
    [UI_LW_REPORT_SAVED] = "Informe guardado",
    [UI_LW_OLD_ADRENO_DRIVER] = "El controlador gráfico de este PC Snapdragon es demasiado antiguo: la imagen puede verse mal y la pantalla puede congelarse. Instala el controlador gráfico de Qualcomm 31.0.121.0 o posterior.\n\nPara ocultar este mensaje, pon adreno_driver_warning = 0 en totk.ini.",
    [UI_MENU_BUG_REPORT] = "Guardar informe (.zip)",
    [UI_MENU_BUG_REPORT_DESC] = "Empaqueta el registro, totk.ini, versión, hardware y nombres de mods en logs/ sin partidas ni claves.",
    [UI_MENU_BUG_REPORT_DONE] = "Guardado",
    [UI_CRASH_MODS_NOTE] = "(%d mod(s) activo(s) — prueba desactivarlos en totk-config → Mods.)",
    [UI_CRASH_DEVICE_LOST_HEAD] = "Dispositivo GPU perdido (-4)",
    [UI_CRASH_DEVICE_LOST_ADVICE] = "Actualiza el driver GPU, cierra OBS (o usa captura de ventana) y desactiva overlays y overclock.",
    [UI_CRASH_VRAM_OOM_HEAD] = "Sin memoria de vídeo (-2)",
    [UI_CRASH_VRAM_OOM_ADVICE] = "Activa \"Comprimir ASTC a BC3\" (astc_bc = 1) en totk-config → Avanzado, baja resolución/sombras y desactiva packs de texturas pesados.",
    [UI_CRASH_RAM_OOM_HEAD] = "Memoria insuficiente",
    [UI_CRASH_RAM_OOM_ADVICE] = "Cierra otros programas y configura el archivo de paginación de Windows en Automático o 16 GB+.",
    [UI_CRASH_GPU_DRIVER_HEAD] = "Fallo en el controlador GPU",
    [UI_CRASH_GPU_DRIVER_ADVICE] = "Actualiza el controlador GPU, borra shader-cache y pipeline-cache y desactiva overlays Vulkan.",
    [UI_CRASH_NO_VULKAN_HEAD] = "Error al iniciar gráficos",
    [UI_CRASH_NO_VULKAN_ADVICE] = "No hay dispositivo Vulkan 1.3 disponible. Actualiza el driver y revisa la GPU en totk-config → Pantalla.",
    [UI_CRASH_GAME_FILES_HEAD] = "Archivos del juego faltantes o dañados",
    [UI_CRASH_GAME_FILES_ADVICE] = "Reconstruye el juego con TotK-Setup desde un dump limpio.",
    [UI_CRASH_MODS_HEAD] = "Error de mod o plugin",
    [UI_CRASH_MODS_ADVICE] = "Revisa totk-config → Mods y combina mods RomFS en conflicto con TKMM.",
    [UI_CRASH_PROFILE_BUSY_HEAD] = "El perfil ya está en uso",
    [UI_CRASH_PROFILE_BUSY_ADVICE] = "Cierra la otra ventana de totk.exe o elige otro perfil.",
    [UI_CRASH_SAVE_ACCESS_HEAD] = "No se pueden escribir partidas",
    [UI_CRASH_SAVE_ACCESS_ADVICE] = "Comprueba el espacio libre, saca el juego de OneDrive/Program Files y exclúyelo del antivirus.",
    [UI_CRASH_CPU_HEAD] = "Instrucciones de CPU no soportadas",
    [UI_CRASH_CPU_ADVICE] = "Reconstruye el juego con TotK-Setup en este PC.",
    [UI_CRASH_INTERNAL_HEAD] = "TotK Recomp se detuvo",
    [UI_CRASH_INTERNAL_ADVICE] = "Tus partidas están a salvo. Pulsa \"Guardar informe (.zip)\" y adjúntalo a un issue de GitHub.",
