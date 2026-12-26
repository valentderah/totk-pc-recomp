// Localized HD Rumble in-game menu strings for all 12 supported menu languages.
// Included by runtime/ui_text.c.

#ifdef _WIN32
#define RH_LIB_FILE "renhdrum.dll"
#else
#define RH_LIB_FILE "librenhdrum-linux-x64.so"
#endif

#define HD_RUMBLE_EN_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Rumble", \
    [UI_MENU_HD_RUMBLE] = "HD Rumble", \
    [UI_MENU_HD_RUMBLE_DESC] = "Supports game HD Rumble across compatible controllers, including Switch Pro Controller, " \
                               "DualSense, and experimental support for Steam Controller (2026) and Switch 2 Pro Controller, " \
                               "and translates HD Rumble for controllers with traditional rotating-weight vibration motors. " \
                               "Requires " RH_LIB_FILE " next to " EXE_FILE ", falling back to standard rumble when missing. " \
                               "Off uses the standard two-motor rumble.", \
    [UI_MENU_HD_TEST] = "Test rumble", \
    [UI_MENU_HD_TEST_DESC] = "Sends a short test pulse to the connected controller.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Connect a controller to see its settings.", \
    [UI_MENU_HD_OTHER] = "Other controllers", \
    [UI_MENU_HD_OTHER_DESC] = "Configure HD Rumble settings for controller families not currently connected.", \
    [UI_MENU_HD_ADVANCED] = "Advanced", \
    [UI_MENU_HD_ADVANCED_DESC] = "Fine-tune per-controller HD Rumble parameters and reset to recommended defaults.", \
    [UI_MENU_HD_RESET] = "Reset to recommended", \
    [UI_MENU_HD_RESET_DESC] = "Restores every HD Rumble option to the core's recommended defaults in totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Recommended", \
    [UI_MENU_HD_CUSTOM] = "Custom", \
    [UI_MENU_HD_STEAM_GRIPS] = "Grips \xC2\xB7 Experimental", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Follows the master switch. If rumble stops, close Steam or reconnect the controller.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Not in use: the controller is connected by USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Not in use: the controller is connected by Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Turn on the parent option above to use this setting.", \
    [UI_MENU_HD_FAM_GENERAL] = "General", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Wired)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Rumble type", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Standard: regular rumble. HD Haptics: detailed voice-coil HD haptics. " \
                                    "HD Haptics+: adds RenHDrum's auxiliary speaker haptics and rumble-reactive " \
                                    "L2/R2 trigger vibration over USB and Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Standard", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Powered by RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD Rumble is off: using normal rumble", \
    [UI_MENU_HD_STATUS_NO_PAD] = "No controller HD Rumble supports: normal rumble", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " not found beside exe: normal rumble", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Connected: %s (%s), HD Rumble", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Connected: %s (%s), standard rumble", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Connected: Switch 2 Pro Controller (USB, experimental), HD Rumble", \
    [UI_MENU_HD_STATUS_DS4] = "Connected: DualShock 4, HD Rumble (2 motors)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Connected: Xbox controller, HD Rumble (2 motors)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Connected: Xbox One S, HD Rumble (4 motors)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: HD Rumble (experimental)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensity", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Overall rumble strength.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Lift weak rumble", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Makes faint rumble easier to feel.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Bluetooth mode", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Detailed (5 ms): every detail, like wired. Compatible: works on every Bluetooth adapter; used automatically when Detailed cannot run.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Detailed (5 ms)|Compatible", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Strength", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Lower it if the rumble feels too strong.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "HD Rumble on Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "The game's HD Rumble translated for the Xbox motors. Off: the standard rumble.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "HD Rumble on DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "The game's HD Rumble translated for the two DualShock 4 motors. Off: the standard rumble.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Send rumble without queuing", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Detailed 5 ms rumble", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Accurate pitch, low band", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Accurate pitch, both bands", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Accent each note", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Send interval (when detailed rumble is off)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Used only while Detailed 5 ms rumble is off.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Slow down during heavy rumble", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Send rumble between button reads", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Mode", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Direct", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Motor strength", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = as the game sends it. Raise it if the rumble feels weak.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Detail on main motor", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Hit accents", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Trigger rumble"

#define HD_RUMBLE_PT_BR_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Vibração", \
    [UI_MENU_HD_RUMBLE] = "Vibração HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Suporta a Vibração HD do jogo em controles compatíveis, incluindo Switch Pro Controller, " \
                               "DualSense e suporte experimental para Steam Controller (2026) e Switch 2 Pro Controller, " \
                               "além de traduzir a Vibração HD para controles com motores de vibração tradicionais. " \
                               "Requer " RH_LIB_FILE " ao lado do executável, voltando à vibração padrão quando ausente. " \
                               "Desligado usa a vibração padrão de dois motores.", \
    [UI_MENU_HD_TEST] = "Testar vibração", \
    [UI_MENU_HD_TEST_DESC] = "Envia um pulso curto de teste ao controle conectado.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Conecte um controle para ver suas configurações.", \
    [UI_MENU_HD_OTHER] = "Outros controles", \
    [UI_MENU_HD_OTHER_DESC] = "Configure a Vibração HD para famílias de controles não conectadas no momento.", \
    [UI_MENU_HD_ADVANCED] = "Avançado", \
    [UI_MENU_HD_ADVANCED_DESC] = "Ajuste os parâmetros de Vibração HD por controle e restaure os padrões recomendados.", \
    [UI_MENU_HD_RESET] = "Restaurar recomendado", \
    [UI_MENU_HD_RESET_DESC] = "Restaura todas as opções de Vibração HD para os padrões recomendados em totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Recomendado", \
    [UI_MENU_HD_CUSTOM] = "Personalizado", \
    [UI_MENU_HD_STEAM_GRIPS] = "Empunhaduras \xC2\xB7 Experimental", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Segue a opção principal. Se a vibração parar, feche o Steam ou reconecte o controle.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Não usado: o controle está conectado por USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Não usado: o controle está conectado por Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Ative a opção principal acima para usar esta configuração.", \
    [UI_MENU_HD_FAM_GENERAL] = "Geral", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Com fio)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Tipo de vibração", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Padrão: vibração comum. HD Haptics: resposta tátil detalhada por bobina de voz. " \
                                    "HD Haptics+: adiciona vibração auxiliar pelo alto-falante do RenHDrum e vibração " \
                                    "nos gatilhos L2/R2 reativa ao jogo via USB e Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Padrão", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Com tecnologia RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Vibração HD desligada: usando vibração normal", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Nenhum controle compatível com Vibração HD: vibração normal", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " não encontrado ao lado do executável: vibração normal", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Conectado: %s (%s), Vibração HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Conectado: %s (%s), vibração padrão", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Conectado: Switch 2 Pro Controller (USB, experimental), Vibração HD", \
    [UI_MENU_HD_STATUS_DS4] = "Conectado: DualShock 4, Vibração HD (2 motores)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Conectado: controle Xbox, Vibração HD (2 motores)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Conectado: Xbox One S, Vibração HD (4 motores)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: Vibração HD (experimental)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensidade", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Força geral da vibração.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Realçar vibração fraca", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Facilita sentir vibrações sutis.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Modo Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Detalhado (5 ms): todos os detalhes, como com fio. Compatível: funciona em qualquer adaptador Bluetooth; usado automaticamente quando Detalhado não puder rodar.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Detalhado (5 ms)|Compatível", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Força", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Reduza se a vibração parecer forte demais.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Vibração HD no Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Vibração HD do jogo traduzida para os motores do Xbox. Desligado: vibração padrão.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Vibração HD no DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Vibração HD do jogo traduzida para os dois motores do DualShock 4. Desligado: vibração padrão.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Enviar vibração sem fila", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Vibração detalhada de 5 ms", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Tom preciso, banda baixa", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Tom preciso, ambas as bandas", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Acentuar cada nota", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Intervalo de envio (com vibração detalhada desligada)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Usado apenas quando a Vibração detalhada de 5 ms está desligada.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Desacelerar durante vibração intensa", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Enviar vibração entre leituras de botão", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Modo", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Direto", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Força do motor", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = como o jogo envia. Aumente se a vibração parecer fraca.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Detalhe no motor principal", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Ênfase em impactos", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Vibração nos gatilhos"

#define HD_RUMBLE_RU_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Вибрация", \
    [UI_MENU_HD_RUMBLE] = "Вибрация HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Поддерживает игровую вибрацию HD на совместимых контроллерах, включая Switch Pro Controller, " \
                               "DualSense, а также экспериментальную поддержку Steam Controller (2026) и Switch 2 Pro Controller, " \
                               "и преобразует вибрацию HD для контроллеров с обычными моторами. " \
                               "Требуется " RH_LIB_FILE " рядом с исполняемым файлом; при отсутствии используется стандартная вибрация. " \
                               "Выкл. использует стандартную вибрацию двумя моторами.", \
    [UI_MENU_HD_TEST] = "Проверка вибрации", \
    [UI_MENU_HD_TEST_DESC] = "Отправляет короткий тестовый импульс на подключённый контроллер.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Подключите контроллер, чтобы увидеть его настройки.", \
    [UI_MENU_HD_OTHER] = "Другие контроллеры", \
    [UI_MENU_HD_OTHER_DESC] = "Настройка вибрации HD для семейств контроллеров, не подключённых сейчас.", \
    [UI_MENU_HD_ADVANCED] = "Дополнительно", \
    [UI_MENU_HD_ADVANCED_DESC] = "Тонкая настройка параметров вибрации HD и сброс к рекомендованным значениям.", \
    [UI_MENU_HD_RESET] = "Сбросить к рекомендованным", \
    [UI_MENU_HD_RESET_DESC] = "Сбрасывает все параметры вибрации HD к рекомендованным значениям в totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Рекомендовано", \
    [UI_MENU_HD_CUSTOM] = "Свои", \
    [UI_MENU_HD_STEAM_GRIPS] = "Рукоятки \xC2\xB7 Экспериментально", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Зависит от основного переключателя. Если вибрация пропала, закройте Steam или переподключите контроллер.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Не используется: контроллер подключён по USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Не используется: контроллер подключён по Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Включите родительский параметр выше, чтобы использовать эту настройку.", \
    [UI_MENU_HD_FAM_GENERAL] = "Общие", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (По кабелю)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Тип вибрации", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Стандартная: обычная вибрация. HD Haptics: детальная тактильная отдача. " \
                                    "HD Haptics+: добавляет вспомогательную отдачу через динамик RenHDrum и вибрацию " \
                                    "курков L2/R2 по USB и Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Стандартная", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Работает на RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Вибрация HD выключена: используется обычная вибрация", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Нет контроллера с поддержкой вибрации HD: обычная вибрация", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " не найден рядом с исполняемым файлом: обычная вибрация", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Подключено: %s (%s), вибрация HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Подключено: %s (%s), стандартная вибрация", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Подключено: Switch 2 Pro Controller (USB, эксперим.), вибрация HD", \
    [UI_MENU_HD_STATUS_DS4] = "Подключено: DualShock 4, вибрация HD (2 мотора)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Подключено: контроллер Xbox, вибрация HD (2 мотора)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Подключено: Xbox One S, вибрация HD (4 мотора)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: вибрация HD (экспериментально)", \
    [UI_MENU_HD_OPT_GAIN] = "Интенсивность", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Общая сила вибрации.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Усиление слабой вибрации", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Делает слабую вибрацию более ощутимой.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Режим Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Детальный (5 мс): вся детализация, как по кабелю. Совместимый: работает с любым адаптером Bluetooth.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Детальный (5 мс)|Совместимый", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Сила", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Уменьшите, если вибрация кажется слишком сильной.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Вибрация HD на Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Преобразование вибрации HD для моторов Xbox. Выкл.: стандартная вибрация.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Вибрация HD на DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Преобразование вибрации HD для двух моторов DualShock 4. Выкл.: стандартная вибрация.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Отправка без очереди", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Детальная вибрация 5 мс", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Точный тон, нижний диапазон", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Точный тон, оба диапазона", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Акцент на каждой ноте", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Интервал отправки (без детальной вибрации)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Используется, только если детальная вибрация 5 мс выключена.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Замедлять при сильной вибрации", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Отправлять между опросами кнопок", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Режим", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Прямой", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Сила моторов", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = как отправляет игра. Увеличьте, если вибрация кажется слабой.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Детали на основном моторе", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Акценты ударов", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Вибрация курков"

#define HD_RUMBLE_ZH_HANS_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "震动", \
    [UI_MENU_HD_RUMBLE] = "HD 震动", \
    [UI_MENU_HD_RUMBLE_DESC] = "在兼容手柄上支持游戏原生 HD 震动，包括 Switch Pro 手柄、DualSense，以及对 Steam Controller (2026) " \
                               "和 Switch 2 Pro 手柄的实验性支持，并将 HD 震动转换适配至传统偏心转子震动马达手柄。" \
                               "需要可执行文件旁的 " RH_LIB_FILE "，缺失时自动回退至标准震动。关闭则使用标准双马达震动。", \
    [UI_MENU_HD_TEST] = "测试震动", \
    [UI_MENU_HD_TEST_DESC] = "向已连接的手柄发送短暂的测试脉冲。", \
    [UI_MENU_HD_NO_CONTROLLER] = "连接手柄以查看其设置。", \
    [UI_MENU_HD_OTHER] = "其他手柄", \
    [UI_MENU_HD_OTHER_DESC] = "配置当前未连接的手柄类型的 HD 震动设置。", \
    [UI_MENU_HD_ADVANCED] = "高级", \
    [UI_MENU_HD_ADVANCED_DESC] = "微调各手柄的 HD 震动参数并恢复推荐默认设置。", \
    [UI_MENU_HD_RESET] = "恢复推荐设置", \
    [UI_MENU_HD_RESET_DESC] = "将 totk.ini 中的所有 HD 震动选项恢复为核心推荐默认值。", \
    [UI_MENU_HD_RECOMMENDED] = "推荐", \
    [UI_MENU_HD_CUSTOM] = "自定义", \
    [UI_MENU_HD_STEAM_GRIPS] = "握把 \xC2\xB7 实验性", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "跟随主开关。如果震动停止，请关闭 Steam 或重新连接手柄。", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "蓝牙", \
    [UI_MENU_HD_WRONG_LINK_USB] = "未生效：手柄当前通过 USB 连接。", \
    [UI_MENU_HD_WRONG_LINK_BT] = "未生效：手柄当前通过蓝牙连接。", \
    [UI_MENU_HD_REQUIRES_PARENT] = "请先开启上方的父选项以使用此设置。", \
    [UI_MENU_HD_FAM_GENERAL] = "通用", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro（有线）", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro（蓝牙）", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "震动类型", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "标准：普通震动。HD 触觉：精细音圈 HD 触觉反馈。" \
                                    "HD 触觉+：通过 USB 和蓝牙增加 RenHDrum 辅助扬声器触觉和 L2/R2 扳机联动震动。", \
    [UI_MENU_HD_TYPE_STANDARD] = "标准", \
    [UI_MENU_HD_TYPE_HD] = "HD 触觉", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD 触觉+", \
    [UI_MENU_HD_CREDIT] = "由 RenHDrum 驱动 (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD 震动已关闭：使用普通震动", \
    [UI_MENU_HD_STATUS_NO_PAD] = "无支持 HD 震动的手柄：使用普通震动", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = "可执行文件旁未找到 " RH_LIB_FILE "：使用普通震动", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "已连接：%s（%s），HD 震动", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "已连接：%s（%s），标准震动", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "已连接：Switch 2 Pro 手柄（USB，实验性），HD 震动", \
    [UI_MENU_HD_STATUS_DS4] = "已连接：DualShock 4，HD 震动（双马达）", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "已连接：Xbox 手柄，HD 震动（双马达）", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "已连接：Xbox One S，HD 震动（四马达）", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam 手柄：HD 震动（实验性）", \
    [UI_MENU_HD_OPT_GAIN] = "强度", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "整体震动强度。", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "增强微弱震动", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "让轻微的震动更容易感受到。", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "蓝牙模式", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "精细（5 毫秒）：与有线同等的全部细节。兼容：适用于所有蓝牙适配器；无法运行精细模式时自动切换。", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "精细 (5 ms)|兼容", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "力度", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "如果震动过强，请调低此项。", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Xbox 上的 HD 震动", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "将游戏 HD 震动转换为 Xbox 马达信号。关闭：标准震动。", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "DualShock 4 上的 HD 震动", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "将游戏 HD 震动转换为 DualShock 4 双马达信号。关闭：标准震动。", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "无队列发送震动", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "5 毫秒精细震动", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "精准音高（低频段）", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "精准音高（双频段）", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "强化每个音符", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "发送间隔（关闭精细震动时）", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "仅在关闭 5 毫秒精细震动时生效。", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "强震动时自动降速", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "在按键读取间隙发送震动", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "模式", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|直连", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "马达强度", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = 游戏原始输出。如果震动偏弱可调高。", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "主马达细节", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "打击强调", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "扳机震动"

#define HD_RUMBLE_DE_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Vibration", \
    [UI_MENU_HD_RUMBLE] = "HD-Vibration", \
    [UI_MENU_HD_RUMBLE_DESC] = "Unterstützt HD-Vibration des Spiels auf kompatiblen Controllern wie Switch Pro Controller, " \
                               "DualSense sowie experimentell Steam Controller (2026) und Switch 2 Pro Controller und " \
                               "übersetzt HD-Vibration für Controller mit herkömmlichen Vibrationsmotoren. " \
                               "Benötigt " RH_LIB_FILE " neben der ausführbaren Datei, sonst Standardvibration. " \
                               "Aus verwendet die normale Zwei-Motoren-Vibration.", \
    [UI_MENU_HD_TEST] = "Vibration testen", \
    [UI_MENU_HD_TEST_DESC] = "Sendet einen kurzen Testimpuls an den verbundenen Controller.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Schließe einen Controller an, um seine Einstellungen zu sehen.", \
    [UI_MENU_HD_OTHER] = "Andere Controller", \
    [UI_MENU_HD_OTHER_DESC] = "HD-Vibration für derzeit nicht verbundene Controller-Familien konfigurieren.", \
    [UI_MENU_HD_ADVANCED] = "Erweitert", \
    [UI_MENU_HD_ADVANCED_DESC] = "HD-Vibrationsparameter pro Controller feinabstimmen und zurücksetzen.", \
    [UI_MENU_HD_RESET] = "Auf Empfehlung zurücksetzen", \
    [UI_MENU_HD_RESET_DESC] = "Setzt alle HD-Vibrationsoptionen auf die empfohlenen Standardwerte in totk.ini zurück.", \
    [UI_MENU_HD_RECOMMENDED] = "Empfohlen", \
    [UI_MENU_HD_CUSTOM] = "Benutzerdef.", \
    [UI_MENU_HD_STEAM_GRIPS] = "Griffe \xC2\xB7 Experimentell", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Folgt dem Hauptschalter. Falls die Vibration stoppt, schließe Steam oder verbinde den Controller neu.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Nicht aktiv: Der Controller ist per USB verbunden.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Nicht aktiv: Der Controller ist per Bluetooth verbunden.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Aktiviere die übergeordnete Option oben, um diese Einstellung zu nutzen.", \
    [UI_MENU_HD_FAM_GENERAL] = "Allgemein", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Kabel)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Vibrationstyp", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Standard: normale Vibration. HD Haptics: detaillierte Schwingspulen-Haptik. " \
                                    "HD Haptics+: ergänzt RenHDrums Lautsprecher-Haptik und vibrationsabhängige " \
                                    "L2/R2-Trigger-Vibration über USB und Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Standard", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Unterstützt von RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD-Vibration ist aus: normale Vibration aktiv", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Kein unterstützter HD-Vibrations-Controller: normale Vibration", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " neben der ausführbaren Datei nicht gefunden: normale Vibration", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Verbunden: %s (%s), HD-Vibration", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Verbunden: %s (%s), Standardvibration", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Verbunden: Switch 2 Pro Controller (USB, experimentell), HD-Vibration", \
    [UI_MENU_HD_STATUS_DS4] = "Verbunden: DualShock 4, HD-Vibration (2 Motoren)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Verbunden: Xbox-Controller, HD-Vibration (2 Motoren)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Verbunden: Xbox One S, HD-Vibration (4 Motoren)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: HD-Vibration (experimentell)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensität", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Gesamte Vibrationsstärke.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Schwache Vibration anheben", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Macht feine Vibrationen besser spürbar.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Bluetooth-Modus", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Detailliert (5 ms): volle Details wie per Kabel. Kompatibel: funktioniert mit jedem Bluetooth-Adapter.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Detailliert (5 ms)|Kompatibel", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Stärke", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Senken, falls die Vibration zu stark ist.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "HD-Vibration auf Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Übersetzt HD-Vibration für die Xbox-Motoren. Aus: Standardvibration.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "HD-Vibration auf DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Übersetzt HD-Vibration für die beiden DualShock-4-Motoren. Aus: Standardvibration.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Vibration ohne Warteschlange senden", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Detaillierte 5-ms-Vibration", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Präzise Tonhöhe, tiefes Band", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Präzise Tonhöhe, beide Bänder", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Jede Note betonen", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Sendeintervall (ohne detaillierte Vibration)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Wird nur genutzt, wenn detaillierte 5-ms-Vibration aus ist.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Bei starker Vibration drosseln", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Vibration zwischen Eingabeabfragen senden", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Modus", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Direkt", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Motorstärke", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = wie vom Spiel gesendet. Erhöhen, falls die Vibration zu schwach ist.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Details am Hauptmotor", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Trefferakzente", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Trigger-Vibration"

#define HD_RUMBLE_FR_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Vibrations", \
    [UI_MENU_HD_RUMBLE] = "Vibrations HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Prend en charge les vibrations HD du jeu sur les manettes compatibles, dont Switch Pro Controller, " \
                               "DualSense, et le support expérimental des Steam Controller (2026) et Switch 2 Pro Controller, " \
                               "et traduit les vibrations HD pour les manettes à moteurs classiques. " \
                               "Nécessite " RH_LIB_FILE " à côté de l'exécutable, sinon revient aux vibrations standard. " \
                               "Désactivé utilise les vibrations standard à deux moteurs.", \
    [UI_MENU_HD_TEST] = "Tester les vibrations", \
    [UI_MENU_HD_TEST_DESC] = "Envoie une courte impulsion de test à la manette connectée.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Connectez une manette pour voir ses paramètres.", \
    [UI_MENU_HD_OTHER] = "Autres manettes", \
    [UI_MENU_HD_OTHER_DESC] = "Configurer les vibrations HD pour les familles de manettes non connectées.", \
    [UI_MENU_HD_ADVANCED] = "Avancé", \
    [UI_MENU_HD_ADVANCED_DESC] = "Affiner les paramètres de vibrations HD par manette et réinitialiser.", \
    [UI_MENU_HD_RESET] = "Rétablir les recommandations", \
    [UI_MENU_HD_RESET_DESC] = "Restaure toutes les options de vibrations HD aux valeurs recommandées dans totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Recommandé", \
    [UI_MENU_HD_CUSTOM] = "Personnalisé", \
    [UI_MENU_HD_STEAM_GRIPS] = "Poignées \xC2\xB7 Expérimental", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Suit l'interrupteur principal. Si les vibrations s'arrêtent, fermez Steam ou reconnectez la manette.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Inactif : la manette est connectée en USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Inactif : la manette est connectée en Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Activez l'option parente ci-dessus pour utiliser ce paramètre.", \
    [UI_MENU_HD_FAM_GENERAL] = "Général", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Filaire)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Type de vibrations", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Standard : vibrations classiques. HD Haptics : retour haptique détaillé. " \
                                    "HD Haptics+ : ajoute le retour auxiliaire via haut-parleur de RenHDrum et les " \
                                    "vibrations des gâchettes L2/R2 en USB et Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Standard", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Propulsé par RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Vibrations HD désactivées : vibrations normales", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Aucune manette compatible vibrations HD : vibrations normales", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " introuvable près de l'exécutable : vibrations normales", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Connectée : %s (%s), vibrations HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Connectée : %s (%s), vibrations standard", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Connectée : Switch 2 Pro Controller (USB, expérimental), vibrations HD", \
    [UI_MENU_HD_STATUS_DS4] = "Connectée : DualShock 4, vibrations HD (2 moteurs)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Connectée : manette Xbox, vibrations HD (2 moteurs)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Connectée : Xbox One S, vibrations HD (4 moteurs)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller : vibrations HD (expérimental)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensité", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Force globale des vibrations.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Rehausser les faibles vibrations", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Rend les vibrations subtiles plus perceptibles.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Mode Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Détaillé (5 ms) : tous les détails comme en filaire. Compatible : fonctionne sur tout adaptateur Bluetooth.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Détaillé (5 ms)|Compatible", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Force", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Réduisez si les vibrations paraissent trop fortes.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Vibrations HD sur Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Vibrations HD du jeu traduites pour les moteurs Xbox. Désactivé : vibrations standard.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Vibrations HD sur DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Vibrations HD du jeu traduites pour les deux moteurs DualShock 4. Désactivé : vibrations standard.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Envoyer sans mise en file", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Vibrations détaillées 5 ms", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Hauteur précise, bande basse", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Hauteur précise, deux bandes", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Accentuer chaque note", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Intervalle d'envoi (hors mode détaillé)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Utilisé uniquement si les vibrations détaillées 5 ms sont désactivées.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Ralentir lors de fortes vibrations", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Envoyer entre les lectures des boutons", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Mode", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Direct", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Force des moteurs", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = tel qu'envoyé par le jeu. Augmentez si les vibrations semblent faibles.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Détails sur le moteur principal", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Accents d'impact", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Vibrations des gâchettes"

#define HD_RUMBLE_ES_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Vibración", \
    [UI_MENU_HD_RUMBLE] = "Vibración HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Admite la vibración HD del juego en mandos compatibles, incluidos Switch Pro Controller, " \
                               "DualSense y soporte experimental para Steam Controller (2026) y Switch 2 Pro Controller, " \
                               "y traduce la vibración HD para mandos con motores tradicionales. " \
                               "Requiere " RH_LIB_FILE " junto al ejecutable; si falta, usa vibración estándar. " \
                               "Desactivado usa la vibración estándar de dos motores.", \
    [UI_MENU_HD_TEST] = "Probar vibración", \
    [UI_MENU_HD_TEST_DESC] = "Envía un pulso breve de prueba al mando conectado.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Conecta un mando para ver sus ajustes.", \
    [UI_MENU_HD_OTHER] = "Otros mandos", \
    [UI_MENU_HD_OTHER_DESC] = "Configura la vibración HD para familias de mandos no conectadas ahora.", \
    [UI_MENU_HD_ADVANCED] = "Avanzado", \
    [UI_MENU_HD_ADVANCED_DESC] = "Ajusta parámetros de vibración HD por mando y restablece los valores recomendados.", \
    [UI_MENU_HD_RESET] = "Restablecer recomendados", \
    [UI_MENU_HD_RESET_DESC] = "Restaura todas las opciones de vibración HD a los valores recomendados en totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Recomendado", \
    [UI_MENU_HD_CUSTOM] = "Personalizado", \
    [UI_MENU_HD_STEAM_GRIPS] = "Empuñaduras \xC2\xB7 Experimental", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Sigue al interruptor principal. Si se detiene la vibración, cierra Steam o reconecta el mando.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "No en uso: el mando está conectado por USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "No en uso: el mando está conectado por Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Activa la opción principal de arriba para usar este ajuste.", \
    [UI_MENU_HD_FAM_GENERAL] = "General", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Cable)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Tipo de vibración", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Estándar: vibración normal. HD Haptics: respuesta háptica detallada. " \
                                    "HD Haptics+: añade háptica auxiliar por altavoz de RenHDrum y vibración reactiva " \
                                    "en gatillos L2/R2 por USB y Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Estándar", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Impulsado por RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Vibración HD desactivada: usando vibración normal", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Ningún mando compatible con vibración HD: vibración normal", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " no encontrado junto al ejecutable: vibración normal", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Conectado: %s (%s), vibración HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Conectado: %s (%s), vibración estándar", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Conectado: Switch 2 Pro Controller (USB, experimental), vibración HD", \
    [UI_MENU_HD_STATUS_DS4] = "Conectado: DualShock 4, vibración HD (2 motores)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Conectado: mando Xbox, vibración HD (2 motores)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Conectado: Xbox One S, vibración HD (4 motores)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: vibración HD (experimental)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensidad", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Fuerza general de la vibración.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Realzar vibración suave", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Hace más perceptibles las vibraciones sutiles.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Modo Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Detallado (5 ms): todo el detalle como por cable. Compatible: funciona con cualquier adaptador Bluetooth.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Detallado (5 ms)|Compatible", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Fuerza", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Bájalo si la vibración se siente demasiado fuerte.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Vibración HD en Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Vibración HD del juego traducida para los motores de Xbox. Desactivado: vibración estándar.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Vibración HD en DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Vibración HD del juego traducida para los dos motores de DualShock 4. Desactivado: vibración estándar.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Enviar vibración sin cola", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Vibración detallada de 5 ms", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Tono preciso, banda baja", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Tono preciso, ambas bandas", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Acentuar cada nota", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Intervalo de envío (sin vibración detallada)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Solo se usa cuando la vibración detallada de 5 ms está desactivada.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Reducir velocidad en vibración intensa", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Enviar vibración entre lecturas de botones", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Modo", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Directo", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Fuerza del motor", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = tal como lo envía el juego. Súbelo si la vibración se nota débil.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Detalle en el motor principal", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Acentos de golpe", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Vibración en gatillos"

#define HD_RUMBLE_IT_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Vibrazione", \
    [UI_MENU_HD_RUMBLE] = "Vibrazione HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Supporta la vibrazione HD del gioco sui controller compatibili, tra cui Switch Pro Controller, " \
                               "DualSense e supporto sperimentale per Steam Controller (2026) e Switch 2 Pro Controller, " \
                               "e traduce la vibrazione HD per controller con motori tradizionali. " \
                               "Richiede " RH_LIB_FILE " accanto all'eseguibile; se assente usa la vibrazione standard. " \
                               "Disattivo usa la vibrazione standard a due motori.", \
    [UI_MENU_HD_TEST] = "Prova vibrazione", \
    [UI_MENU_HD_TEST_DESC] = "Invia un breve impulso di prova al controller connesso.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Collega un controller per vederne le impostazioni.", \
    [UI_MENU_HD_OTHER] = "Altri controller", \
    [UI_MENU_HD_OTHER_DESC] = "Configura la vibrazione HD per famiglie di controller non connesse ora.", \
    [UI_MENU_HD_ADVANCED] = "Avanzate", \
    [UI_MENU_HD_ADVANCED_DESC] = "Regola i parametri della vibrazione HD per controller e ripristina i valori consigliati.", \
    [UI_MENU_HD_RESET] = "Ripristina consigliati", \
    [UI_MENU_HD_RESET_DESC] = "Ripristina tutte le opzioni di vibrazione HD ai valori consigliati in totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Consigliato", \
    [UI_MENU_HD_CUSTOM] = "Personalizzato", \
    [UI_MENU_HD_STEAM_GRIPS] = "Impugnature \xC2\xB7 Sperimentale", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Segue l'interruttore principale. Se la vibrazione si ferma, chiudi Steam o ricollega il controller.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Non in uso: il controller è connesso via USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Non in uso: il controller è connesso via Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Attiva l'opzione principale sopra per usare questa impostazione.", \
    [UI_MENU_HD_FAM_GENERAL] = "Generali", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Cavo)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Tipo di vibrazione", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Standard: vibrazione normale. HD Haptics: feedback aptico dettagliato. " \
                                    "HD Haptics+: aggiunge l'aptica ausiliaria via altoparlante di RenHDrum e la " \
                                    "vibrazione reattiva sui grilletti L2/R2 via USB e Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Standard", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Basato su RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Vibrazione HD disattiva: vibrazione normale in uso", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Nessun controller supportato per vibrazione HD: vibrazione normale", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " non trovato accanto all'eseguibile: vibrazione normale", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Connesso: %s (%s), vibrazione HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Connesso: %s (%s), vibrazione standard", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Connesso: Switch 2 Pro Controller (USB, sperimentale), vibrazione HD", \
    [UI_MENU_HD_STATUS_DS4] = "Connesso: DualShock 4, vibrazione HD (2 motori)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Connesso: controller Xbox, vibrazione HD (2 motori)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Connesso: Xbox One S, vibrazione HD (4 motori)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: vibrazione HD (sperimentale)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensità", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Forza complessiva della vibrazione.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Esalta vibrazione debole", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Rende più percepibili le vibrazioni leggere.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Modalità Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Dettagliata (5 ms): ogni dettaglio come via cavo. Compatibile: funziona con ogni adattatore Bluetooth.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Dettagliata (5 ms)|Compatibile", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Forza", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Riduci se la vibrazione sembra troppo forte.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Vibrazione HD su Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Vibrazione HD del gioco tradotta per i motori Xbox. Disattivo: vibrazione standard.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Vibrazione HD su DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Vibrazione HD del gioco tradotta per i due motori DualShock 4. Disattivo: vibrazione standard.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Invia vibrazione senza coda", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Vibrazione dettagliata 5 ms", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Tono preciso, banda bassa", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Tono preciso, entrambe le bande", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Accentua ogni nota", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Intervallo di invio (senza modalità dettagliata)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Usato solo quando la vibrazione dettagliata 5 ms è disattiva.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Rallenta durante vibrazioni intense", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Invia vibrazione tra le letture dei tasti", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Modalità", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Diretta", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Forza motore", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = come inviato dal gioco. Aumenta se la vibrazione sembra debole.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Dettaglio sul motore principale", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Accenti sugli impatti", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Vibrazione grilletti"

#define HD_RUMBLE_NL_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Trillen", \
    [UI_MENU_HD_RUMBLE] = "HD-trillen", \
    [UI_MENU_HD_RUMBLE_DESC] = "Ondersteunt HD-trillen van de game op compatibele controllers, waaronder Switch Pro Controller, " \
                               "DualSense en experimentele ondersteuning voor Steam Controller (2026) en Switch 2 Pro Controller, " \
                               "en vertaalt HD-trillen voor controllers met traditionele trilmotoren. " \
                               "Vereist " RH_LIB_FILE " naast het uitvoerbare bestand; valt anders terug op standaard trillen. " \
                               "Uit gebruikt standaard trillen met twee motoren.", \
    [UI_MENU_HD_TEST] = "Trillen testen", \
    [UI_MENU_HD_TEST_DESC] = "Stuurt een korte testpuls naar de verbonden controller.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Sluit een controller aan om zijn instellingen te zien.", \
    [UI_MENU_HD_OTHER] = "Andere controllers", \
    [UI_MENU_HD_OTHER_DESC] = "Configureer HD-trillen voor controllerfamilies die nu niet zijn aangesloten.", \
    [UI_MENU_HD_ADVANCED] = "Geavanceerd", \
    [UI_MENU_HD_ADVANCED_DESC] = "Stel HD-trilparameters per controller fijn af en herstel aanbevolen standaarden.", \
    [UI_MENU_HD_RESET] = "Herstel aanbevolen", \
    [UI_MENU_HD_RESET_DESC] = "Herstelt alle HD-trilopties naar de aanbevolen waarden in totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Aanbevolen", \
    [UI_MENU_HD_CUSTOM] = "Aangepast", \
    [UI_MENU_HD_STEAM_GRIPS] = "Handgrepen \xC2\xB7 Experimenteel", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Volgt de hoofdschakelaar. Als trillen stopt, sluit Steam of verbind de controller opnieuw.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Niet in gebruik: de controller is verbonden via USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Niet in gebruik: de controller is verbonden via Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Schakel de bovenliggende optie hierboven in om dit te gebruiken.", \
    [UI_MENU_HD_FAM_GENERAL] = "Algemeen", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Bedraad)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Triltype", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Standaard: normaal trillen. HD Haptics: gedetailleerde haptische feedback. " \
                                    "HD Haptics+: voegt RenHDrums luidspreker-haptiek en trilreactieve " \
                                    "L2/R2-triggertrillingen toe via USB en Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Standaard", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Aangedreven door RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD-trillen staat uit: normaal trillen actief", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Geen ondersteunde HD-trilcontroller: normaal trillen", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = RH_LIB_FILE " niet gevonden naast het programma: normaal trillen", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Verbonden: %s (%s), HD-trillen", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Verbonden: %s (%s), standaard trillen", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Verbonden: Switch 2 Pro Controller (USB, experimenteel), HD-trillen", \
    [UI_MENU_HD_STATUS_DS4] = "Verbonden: DualShock 4, HD-trillen (2 motoren)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Verbonden: Xbox-controller, HD-trillen (2 motoren)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Verbonden: Xbox One S, HD-trillen (4 motoren)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: HD-trillen (experimenteel)", \
    [UI_MENU_HD_OPT_GAIN] = "Intensiteit", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Algemene trilsterkte.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Zwak trillen versterken", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Maakt lichte trillingen beter voelbaar.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Bluetooth-modus", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Gedetailleerd (5 ms): alle details zoals bedraad. Compatibel: werkt op elke Bluetooth-adapter.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Gedetailleerd (5 ms)|Compatibel", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Sterkte", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Verlaag dit als het trillen te sterk aanvoelt.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "HD-trillen op Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "HD-trillen vertaald voor Xbox-motoren. Uit: standaard trillen.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "HD-trillen op DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "HD-trillen vertaald voor de twee DualShock 4-motoren. Uit: standaard trillen.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Trillen verzenden zonder wachtrij", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Gedetailleerd 5 ms-trillen", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Nauwkeurige toonhoogte, lage band", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Nauwkeurige toonhoogte, beide banden", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Elke noot accentueren", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Verzendinterval (zonder gedetailleerd trillen)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Alleen gebruikt wanneer gedetailleerd 5 ms-trillen uit staat.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Vertragen bij zwaar trillen", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Trillen verzenden tussen knoplezingen", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Modus", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Direct", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Motorsterkte", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = zoals de game het stuurt. Verhoog als trillen zwak voelt.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Detail op hoofdmotor", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Trefferaccenten", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Triggertrillen"

#define HD_RUMBLE_JA_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "振動", \
    [UI_MENU_HD_RUMBLE] = "HD振動", \
    [UI_MENU_HD_RUMBLE_DESC] = "Switch Pro コントローラー、DualSense、および実験的対応の Steam Controller (2026) や " \
                               "Switch 2 Pro コントローラーでゲームの HD振動に対応し、従来の回転モーター式コントローラー向けにも " \
                               "HD振動を変換します。実行ファイルと同じ場所に " RH_LIB_FILE " が必要で、無い場合は標準振動にフォールバックします。" \
                               "オフでは標準の2モーター振動を使用します。", \
    [UI_MENU_HD_TEST] = "振動をテスト", \
    [UI_MENU_HD_TEST_DESC] = "接続中のコントローラーに短いテスト振動を送ります。", \
    [UI_MENU_HD_NO_CONTROLLER] = "設定を表示するにはコントローラーを接続してください。", \
    [UI_MENU_HD_OTHER] = "その他のコントローラー", \
    [UI_MENU_HD_OTHER_DESC] = "現在接続されていないコントローラー系統の HD振動を設定します。", \
    [UI_MENU_HD_ADVANCED] = "詳細設定", \
    [UI_MENU_HD_ADVANCED_DESC] = "コントローラーごとの HD振動パラメーターを調整・初期化します。", \
    [UI_MENU_HD_RESET] = "推奨設定に戻す", \
    [UI_MENU_HD_RESET_DESC] = "totk.ini のすべての HD振動オプションを推奨値に戻します。", \
    [UI_MENU_HD_RECOMMENDED] = "推奨", \
    [UI_MENU_HD_CUSTOM] = "カスタム", \
    [UI_MENU_HD_STEAM_GRIPS] = "グリップ \xC2\xB7 実験的", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "メインスイッチに連動します。振動が止まった場合は Steam を終了するか再接続してください。", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "無効：コントローラーは USB で接続されています。", \
    [UI_MENU_HD_WRONG_LINK_BT] = "無効：コントローラーは Bluetooth で接続されています。", \
    [UI_MENU_HD_REQUIRES_PARENT] = "この設定を使うには上の親オプションをオンにしてください。", \
    [UI_MENU_HD_FAM_GENERAL] = "全般", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro（有線）", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro（Bluetooth）", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "振動タイプ", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "標準：通常の振動。HD ハプティクス：繊細なボイスコイル振動。" \
                                    "HD ハプティクス+：USB および Bluetooth で RenHDrum の補助スピーカー振動と " \
                                    "L2/R2 トリガー連動振動を追加します。", \
    [UI_MENU_HD_TYPE_STANDARD] = "標準", \
    [UI_MENU_HD_TYPE_HD] = "HD ハプティクス", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD ハプティクス+", \
    [UI_MENU_HD_CREDIT] = "Powered by RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD振動はオフ：通常の振動を使用中", \
    [UI_MENU_HD_STATUS_NO_PAD] = "HD振動対応コントローラーなし：通常の振動", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = "実行ファイル横に " RH_LIB_FILE " が見つかりません：通常の振動", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "接続中：%s（%s）、HD振動", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "接続中：%s（%s）、標準振動", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "接続中：Switch 2 Pro コントローラー（USB、実験的）、HD振動", \
    [UI_MENU_HD_STATUS_DS4] = "接続中：DualShock 4、HD振動（2モーター）", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "接続中：Xbox コントローラー、HD振動（2モーター）", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "接続中：Xbox One S、HD振動（4モーター）", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller：HD振動（実験的）", \
    [UI_MENU_HD_OPT_GAIN] = "強さ", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "全体の振動の強さ。", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "弱い振動を持ち上げる", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "かすかな振動を感じやすくします。", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Bluetooth モード", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "詳細 (5 ms)：有線並みの表現。互換：すべての Bluetooth アダプターで動作します。", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "詳細 (5 ms)|互換", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "強度", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "振動が強すぎる場合は下げてください。", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Xbox で HD振動", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "ゲームの HD振動を Xbox モーターへ変換します。オフ：標準振動。", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "DualShock 4 で HD振動", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "ゲームの HD振動を DualShock 4 の2モーターへ変換します。オフ：標準振動。", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "キューなしで振動を送信", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "詳細 5 ms 振動", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "正確な音程（低域）", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "正確な音程（両帯域）", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "各音の輪郭を強調", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "送信間隔（詳細振動オフ時）", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "詳細 5 ms 振動がオフのときのみ使用されます。", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "強い振動時に減速", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "入力読み取りの間に振動を送信", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "モード", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|ダイレクト", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "モーター強度", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = ゲーム出力そのまま。弱く感じる場合は上げてください。", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "メインモーターの詳細表現", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "打撃アクセント", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "トリガー振動"

#define HD_RUMBLE_KO_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "진동", \
    [UI_MENU_HD_RUMBLE] = "HD 진동", \
    [UI_MENU_HD_RUMBLE_DESC] = "Switch Pro 컨트롤러, DualSense 및 실험적 지원 대상인 Steam Controller (2026)와 " \
                               "Switch 2 Pro 컨트롤러에서 게임의 HD 진동을 지원하며, 일반 회전 모터 컨트롤러용으로 " \
                               "HD 진동을 변환합니다. 실행 파일 옆에 " RH_LIB_FILE "이 필요하며 없으면 기본 진동으로 전환됩니다. " \
                               "끄면 기본 듀얼 모터 진동을 사용합니다.", \
    [UI_MENU_HD_TEST] = "진동 테스트", \
    [UI_MENU_HD_TEST_DESC] = "연결된 컨트롤러에 짧은 테스트 진동을 보냅니다.", \
    [UI_MENU_HD_NO_CONTROLLER] = "설정을 보려면 컨트롤러를 연결하세요.", \
    [UI_MENU_HD_OTHER] = "다른 컨트롤러", \
    [UI_MENU_HD_OTHER_DESC] = "현재 연결되지 않은 컨트롤러 계열의 HD 진동 설정을 구성합니다.", \
    [UI_MENU_HD_ADVANCED] = "고급", \
    [UI_MENU_HD_ADVANCED_DESC] = "컨트롤러별 HD 진동 매개변수를 미세 조정하고 권장값으로 초기화합니다.", \
    [UI_MENU_HD_RESET] = "권장값으로 초기화", \
    [UI_MENU_HD_RESET_DESC] = "totk.ini의 모든 HD 진동 옵션을 권장 기본값으로 되돌립니다.", \
    [UI_MENU_HD_RECOMMENDED] = "권장", \
    [UI_MENU_HD_CUSTOM] = "사용자 지정", \
    [UI_MENU_HD_STEAM_GRIPS] = "그립 \xC2\xB7 실험적", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "메인 스위치를 따릅니다. 진동이 멈추면 Steam을 종료하거나 컨트롤러를 다시 연결하세요.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "사용 안 함: 컨트롤러가 USB로 연결되어 있습니다.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "사용 안 함: 컨트롤러가 Bluetooth로 연결되어 있습니다.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "이 설정을 사용하려면 위의 상위 옵션을 켜세요.", \
    [UI_MENU_HD_FAM_GENERAL] = "일반", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (유선)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "진동 유형", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "표준: 일반 진동. HD 햅틱: 세밀한 보이스 코일 HD 햅틱. " \
                                    "HD 햅틱+: USB 및 Bluetooth에서 RenHDrum 보조 스피커 햅틱과 " \
                                    "L2/R2 트리거 연동 진동을 추가합니다.", \
    [UI_MENU_HD_TYPE_STANDARD] = "표준", \
    [UI_MENU_HD_TYPE_HD] = "HD 햅틱", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD 햅틱+", \
    [UI_MENU_HD_CREDIT] = "RenHDrum 제공 (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "HD 진동 꺼짐: 일반 진동 사용 중", \
    [UI_MENU_HD_STATUS_NO_PAD] = "HD 진동 지원 컨트롤러 없음: 일반 진동", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = "실행 파일 옆에 " RH_LIB_FILE " 없음: 일반 진동", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "연결됨: %s (%s), HD 진동", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "연결됨: %s (%s), 표준 진동", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "연결됨: Switch 2 Pro 컨트롤러 (USB, 실험적), HD 진동", \
    [UI_MENU_HD_STATUS_DS4] = "연결됨: DualShock 4, HD 진동 (2모터)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "연결됨: Xbox 컨트롤러, HD 진동 (2모터)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "연결됨: Xbox One S, HD 진동 (4모터)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam 컨트롤러: HD 진동 (실험적)", \
    [UI_MENU_HD_OPT_GAIN] = "강도", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "전체 진동 세기입니다.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "약한 진동 보강", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "미세한 진동을 더 잘 느끼게 합니다.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Bluetooth 모드", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "정밀 (5 ms): 유선과 동일한 디테일. 호환: 모든 Bluetooth 어댑터에서 동작합니다.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "정밀 (5 ms)|호환", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "세기", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "진동이 너무 강하면 낮추세요.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Xbox에서 HD 진동", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "게임의 HD 진동을 Xbox 모터용으로 변환합니다. 끄기: 표준 진동.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "DualShock 4에서 HD 진동", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "게임의 HD 진동을 DualShock 4 모터용으로 변환합니다. 끄기: 표준 진동.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "대기열 없이 진동 전송", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "정밀 5 ms 진동", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "정확한 음정 (저역대)", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "정확한 음정 (양 대역)", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "각 음표 강조", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "전송 간격 (정밀 진동 꺼짐 시)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "정밀 5 ms 진동이 꺼져 있을 때만 사용됩니다.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "강한 진동 시 속도 완화", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "버튼 입력 사이에 진동 전송", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "모드", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|직접", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "모터 강도", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = 게임 원본 출력. 진동이 약하면 높이세요.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "메인 모터 디테일", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "타격 강조", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "트리거 진동"

#define HD_RUMBLE_VI_TEXTS \
    [UI_MENU_GROUP_HD_RUMBLE] = "Rung", \
    [UI_MENU_HD_RUMBLE] = "Rung HD", \
    [UI_MENU_HD_RUMBLE_DESC] = "Hỗ trợ Rung HD của game trên tay cầm tương thích gồm Switch Pro Controller, DualSense, " \
                               "hỗ trợ thử nghiệm cho Steam Controller (2026) và Switch 2 Pro Controller, đồng thời " \
                               "chuyển đổi Rung HD cho tay cầm dùng mô-tơ rung truyền thống. Cần " RH_LIB_FILE " cạnh tệp " \
                               "chạy, nếu thiếu sẽ dùng rung tiêu chuẩn. Tắt sẽ dùng rung hai mô-tơ tiêu chuẩn.", \
    [UI_MENU_HD_TEST] = "Thử rung", \
    [UI_MENU_HD_TEST_DESC] = "Gửi một xung thử ngắn tới tay cầm đang kết nối.", \
    [UI_MENU_HD_NO_CONTROLLER] = "Kết nối tay cầm để xem cài đặt của nó.", \
    [UI_MENU_HD_OTHER] = "Tay cầm khác", \
    [UI_MENU_HD_OTHER_DESC] = "Cấu hình Rung HD cho các dòng tay cầm hiện chưa kết nối.", \
    [UI_MENU_HD_ADVANCED] = "Nâng cao", \
    [UI_MENU_HD_ADVANCED_DESC] = "Tinh chỉnh tham số Rung HD theo tay cầm và khôi phục mặc định khuyến nghị.", \
    [UI_MENU_HD_RESET] = "Khôi phục khuyến nghị", \
    [UI_MENU_HD_RESET_DESC] = "Khôi phục mọi tùy chọn Rung HD về mặc định khuyến nghị trong totk.ini.", \
    [UI_MENU_HD_RECOMMENDED] = "Khuyến nghị", \
    [UI_MENU_HD_CUSTOM] = "Tùy chỉnh", \
    [UI_MENU_HD_STEAM_GRIPS] = "Tay nắm \xC2\xB7 Thử nghiệm", \
    [UI_MENU_HD_STEAM_GRIPS_DESC] = "Theo công tắc chính. Nếu rung dừng, hãy đóng Steam hoặc kết nối lại tay cầm.", \
    [UI_MENU_HD_LINK_USB] = "USB", \
    [UI_MENU_HD_LINK_BT] = "Bluetooth", \
    [UI_MENU_HD_WRONG_LINK_USB] = "Không dùng: tay cầm đang kết nối qua USB.", \
    [UI_MENU_HD_WRONG_LINK_BT] = "Không dùng: tay cầm đang kết nối qua Bluetooth.", \
    [UI_MENU_HD_REQUIRES_PARENT] = "Bật tùy chọn cha phía trên để dùng cài đặt này.", \
    [UI_MENU_HD_FAM_GENERAL] = "Chung", \
    [UI_MENU_HD_FAM_SWITCH] = "Switch Pro / Switch 2 Pro", \
    [UI_MENU_HD_FAM_SWITCH_USB] = "Switch Pro / Switch 2 Pro (Có dây)", \
    [UI_MENU_HD_FAM_SWITCH_BT] = "Switch Pro / Switch 2 Pro (Bluetooth)", \
    [UI_MENU_HD_FAM_DUALSENSE] = "DualSense / Edge", \
    [UI_MENU_HD_FAM_XBOX] = "Xbox", \
    [UI_MENU_HD_FAM_STEAM] = "Steam Controller (2026)", \
    [UI_MENU_HD_RUMBLE_TYPE] = "Kiểu rung", \
    [UI_MENU_HD_RUMBLE_TYPE_DESC] = "Tiêu chuẩn: rung thường. HD Haptics: phản hồi xúc giác chi tiết. " \
                                    "HD Haptics+: thêm xúc giác loa phụ của RenHDrum và rung cò L2/R2 theo độ rung " \
                                    "qua USB và Bluetooth.", \
    [UI_MENU_HD_TYPE_STANDARD] = "Tiêu chuẩn", \
    [UI_MENU_HD_TYPE_HD] = "HD Haptics", \
    [UI_MENU_HD_TYPE_HD_PLUS] = "HD Haptics+", \
    [UI_MENU_HD_CREDIT] = "Vận hành bởi RenHDrum (github.com/trzz1214/RenHDrum)", \
    [UI_MENU_HD_STATUS_OFF] = "Rung HD đang tắt: dùng rung thường", \
    [UI_MENU_HD_STATUS_NO_PAD] = "Không có tay cầm hỗ trợ Rung HD: dùng rung thường", \
    [UI_MENU_HD_STATUS_MISSING_LIB] = "Không thấy " RH_LIB_FILE " cạnh tệp chạy: dùng rung thường", \
    [UI_MENU_HD_STATUS_CONNECTED_HD] = "Đã kết nối: %s (%s), Rung HD", \
    [UI_MENU_HD_STATUS_CONNECTED_STD] = "Đã kết nối: %s (%s), rung tiêu chuẩn", \
    [UI_MENU_HD_STATUS_SWITCH2_USB] = "Đã kết nối: Switch 2 Pro Controller (USB, thử nghiệm), Rung HD", \
    [UI_MENU_HD_STATUS_DS4] = "Đã kết nối: DualShock 4, Rung HD (2 mô-tơ)", \
    [UI_MENU_HD_STATUS_XBOX_2M] = "Đã kết nối: tay cầm Xbox, Rung HD (2 mô-tơ)", \
    [UI_MENU_HD_STATUS_XBOX_4M] = "Đã kết nối: Xbox One S, Rung HD (4 mô-tơ)", \
    [UI_MENU_HD_STATUS_STEAM] = "Steam Controller: Rung HD (thử nghiệm)", \
    [UI_MENU_HD_OPT_GAIN] = "Cường độ", \
    [UI_MENU_HD_OPT_GAIN_DESC] = "Độ mạnh rung tổng thể.", \
    [UI_MENU_HD_OPT_LOW_BOOST] = "Tăng rung nhẹ", \
    [UI_MENU_HD_OPT_LOW_BOOST_DESC] = "Giúp dễ cảm nhận các rung động nhẹ hơn.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE] = "Chế độ Bluetooth", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC] = "Chi tiết (5 ms): đầy đủ chi tiết như có dây. Tương thích: chạy trên mọi bộ thu Bluetooth.", \
    [UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES] = "Chi tiết (5 ms)|Tương thích", \
    [UI_MENU_HD_OPT_DS_VOLUME] = "Độ mạnh", \
    [UI_MENU_HD_OPT_DS_VOLUME_DESC] = "Giảm xuống nếu cảm thấy rung quá mạnh.", \
    [UI_MENU_HD_OPT_XBOX_ENABLED] = "Rung HD trên Xbox", \
    [UI_MENU_HD_OPT_XBOX_ENABLED_DESC] = "Chuyển đổi Rung HD của game cho mô-tơ Xbox. Tắt: rung tiêu chuẩn.", \
    [UI_MENU_HD_OPT_DS4_ENABLED] = "Rung HD trên DualShock 4", \
    [UI_MENU_HD_OPT_DS4_ENABLED_DESC] = "Chuyển đổi Rung HD của game cho hai mô-tơ DualShock 4. Tắt: rung tiêu chuẩn.", \
    [UI_MENU_HD_OPT_USB_NO_QUEUE] = "Gửi rung không xếp hàng", \
    [UI_MENU_HD_OPT_ENVELOPE_5MS] = "Rung chi tiết 5 ms", \
    [UI_MENU_HD_OPT_FREQ_LOW] = "Cao độ chính xác, dải thấp", \
    [UI_MENU_HD_OPT_FREQ_BOTH] = "Cao độ chính xác, hai dải", \
    [UI_MENU_HD_OPT_CRISP_NOTES] = "Nhấn từng nốt", \
    [UI_MENU_HD_OPT_USB_INTERVAL] = "Chu kỳ gửi (khi tắt rung chi tiết)", \
    [UI_MENU_HD_OPT_USB_INTERVAL_DESC] = "Chỉ dùng khi Rung chi tiết 5 ms đang tắt.", \
    [UI_MENU_HD_OPT_USB_AUTO_SLOW] = "Giảm tốc khi rung mạnh", \
    [UI_MENU_HD_OPT_BT_AFTER_INPUT] = "Gửi rung giữa các lần đọc nút", \
    [UI_MENU_HD_OPT_XBOX_MODE] = "Chế độ", \
    [UI_MENU_HD_OPT_XBOX_MODE_CHOICES] = "RenHDrum|Trực tiếp", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH] = "Độ mạnh mô-tơ", \
    [UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC] = "100% = theo tín hiệu gốc từ game. Tăng nếu rung hơi yếu.", \
    [UI_MENU_HD_OPT_XBOX_DETAIL] = "Chi tiết trên mô-tơ chính", \
    [UI_MENU_HD_OPT_XBOX_ACCENTS] = "Nhấn va chạm", \
    [UI_MENU_HD_OPT_XBOX_TRIGGER_MIX] = "Rung cò"
