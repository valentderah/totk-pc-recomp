from pathlib import Path

p = Path("installer/gui.py")
s = p.read_text(encoding="utf-8")

s = s.replace(
"""COLOR = {PENDING: '#808080', RUNNING: '#1a5fb4', DONE: '#26a269', SKIPPED: '#808080', FAILED: '#c01c28'}
HEADING = '#303030'  # section titles, the details link and the update line: dark grey, no accent colour
MUTED = '#6b6b6b'    # secondary text: the details and the footer notice
""",
"""COLOR = {PENDING: '#888888', RUNNING: '#70a7ff', DONE: '#63c78b', SKIPPED: '#888888', FAILED: '#ff7474'}
HEADING = '#e6e6e6'  # section titles, the details link and the update line
MUTED = '#a6a6a6'    # secondary text: the details and the footer notice
DARK_BG = '#1c1c1c'
DARK_PANEL = '#252525'
DARK_FIELD = '#303030'
DARK_BORDER = '#3b3b3b'
NOTICE_BG = '#3a3020'
NOTICE_FG = '#f0cf82'
""")

s = s.replace(
"""def use_sun_valley(root, ui_font):
    \"\"\"Switch the window to the light Sun Valley theme; False leaves the platform theme when it does not load.

    The theme sizes its fonts in pixels, which Tk does not scale with the display; they are turned into points (96 DPI
    pixels * 0.75) so they grow with tk scaling like the rest of the window. Its Segoe UI Variable families exist on
    Windows 11 only; elsewhere the fonts take `ui_font`, bold where the theme asked for Semibold. The theme's images
    (check boxes, button and field borders) stay at their 100% pixel size.

    sv.tcl answers <<ThemeChanged>> with configure_colors, whose tk_setPalette writes the theme's text and background
    colour into every widget and into the option database, over the colours of our label styles (errors, notices,
    muted text). The binding is dropped before the switch and the ttk half of configure_colors is done here.\"\"\"
    try:
        root.tk.call('source', str(SUN_VALLEY))
        root.bind_class('Tk', '<<ThemeChanged>>', '')
        style = ttk.Style(root)
        style.theme_use('sun-valley-light')
        c = {k: root.tk.call('set', f'ttk::theme::sv_light::colors(-{k})') for k in ('fg', 'bg', 'disfg', 'selfg', 'selbg')}
""",
"""def use_sun_valley(root, ui_font):
    \"\"\"Switch the window to the dark Sun Valley theme; False leaves the platform theme when it does not load.

    The theme sizes its fonts in pixels, which Tk does not scale with the display; they are turned into points (96 DPI
    pixels * 0.75) so they grow with tk scaling like the rest of the window. Its Segoe UI Variable families exist on
    Windows 11 only; elsewhere the fonts take `ui_font`, bold where the theme asked for Semibold. The theme's images
    (check boxes, button and field borders) stay at their 100% pixel size.

    sv.tcl answers <<ThemeChanged>> with configure_colors, whose tk_setPalette writes the theme's text and background
    colour into every widget and into the option database, over the colours of our label styles. The binding is dropped
    before the switch and the ttk half of configure_colors is done here.\"\"\"
    try:
        root.tk.call('source', str(SUN_VALLEY))
        root.bind_class('Tk', '<<ThemeChanged>>', '')
        style = ttk.Style(root)
        style.theme_use('sun-valley-dark')
        c = {k: root.tk.call('set', f'ttk::theme::sv_dark::colors(-{k})')
             for k in ('fg', 'bg', 'disfg', 'selfg', 'selbg')}
""")

s = s.replace(
"""        style.map('.', foreground=[('disabled', c['disfg'])])
        root.configure(background=c['bg'])
""",
"""        style.map('.', foreground=[('disabled', c['disfg'])],
                  fieldbackground=[('readonly', DARK_FIELD), ('disabled', DARK_PANEL)])
        style.configure('TFrame', background=c['bg'])
        style.configure('TLabel', background=c['bg'], foreground=c['fg'])
        style.configure('TEntry', fieldbackground=DARK_FIELD, foreground=c['fg'])
        style.configure('TCombobox', fieldbackground=DARK_FIELD, foreground=c['fg'],
                        selectbackground=c['selbg'], selectforeground=c['selfg'])
        style.configure('TCheckbutton', background=c['bg'], foreground=c['fg'])
        style.configure('TProgressbar', background='#3b82f6', troughcolor=DARK_FIELD)
        root.configure(background=c['bg'])
""")

s = s.replace(
"""        self.sun_valley = use_sun_valley(root, self.ui_font)
""",
"""        self.sun_valley = use_sun_valley(root, self.ui_font)
""")

s = s.replace(
"""        style.configure('Notice.TLabel', background='#fff3cd', foreground='#664d03', padding=dpi.px(8))
        style.configure('Err.TLabel', foreground='#c01c28')
        style.configure('Version.TLabel', foreground='#808080')
""",
"""        style.configure('Notice.TLabel', background=NOTICE_BG, foreground=NOTICE_FG, padding=dpi.px(8))
        style.configure('Err.TLabel', foreground='#ff7474')
        style.configure('Version.TLabel', foreground='#888888')
""")

s = s.replace(
"""        self.log = tk.Text(self.log_frame, height=10, wrap='word', state='disabled', font=(self.mono_font, 9))
""",
"""        self.log = tk.Text(self.log_frame, height=10, wrap='word', state='disabled', font=(self.mono_font, 9),
                           background=DARK_FIELD, foreground='#e6e6e6', insertbackground='#e6e6e6',
                           selectbackground='#315a91', selectforeground='#ffffff',
                           relief='flat', borderwidth=0, highlightthickness=1, highlightbackground=DARK_BORDER,
                           highlightcolor='#70a7ff')
""")

# Make the existing Canvas-backed scroll areas follow the dark theme after the root theme has loaded.
s = s.replace(
"""        background = ttk.Style(parent).lookup('TFrame', 'background') or parent.winfo_toplevel().cget('background')
""",
"""        background = DARK_BG
""")

p.write_text(s, encoding="utf-8")
