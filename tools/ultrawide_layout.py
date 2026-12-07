# Adapted from MacNativeGames games/totk/scripts/ultrawide_layout.py @ 933b6a0 (MIT, Copyright (c) 2026
# MacNativeGames contributors). Used by tools/make_romfs_patches.py --aspect.
"""The game's UI layouts for a canvas of another shape than 16:9 (output_res = 3440x1440 or 1280x800 in totk.ini),
edited in place in the decompressed UI/LayoutArchive/Common.Product.*.blarc (tools/make_romfs_patches.py --aspect).

The game lays its UI out on a 1920x1080 grid and maps that grid onto the canvas, so on a 21:9 canvas every layout comes
out 34% too wide and on a 16:10 one 11% too tall. Here each layout's root pane is scaled back to 16:9 on the stretched
axis (scale x = 16/9 over the aspect when wider, scale y = the aspect over 16/9 when narrower), backgrounds that must
cover the whole screen are stretched back, and the HUD's parts move out to the screen's corners (wider) or its top and
bottom edges (narrower). The pane list and the distances are the ones the community TOTK-Ultrawide mod for emulators
found for 1.0.0 .. 1.2.1 (GPL; only those values are taken, no code; THIRD_PARTY_NOTICES.md). This is an independent
implementation, checked against 1.2.1's Common.Product.110 and 1.4.3's Common.Product.140: every pane is found by name
and every pane field and animation key holds the value the edit expects before it is written.
"""
import math
import struct

# BFLYT pane sections (pan1, pic1, txt1, ...): name at +12 (24 bytes), translate x / y at +44 / +48, scale x / y at +68 / +72,
# size (width) at +76.
PANE_MAGICS = (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1')
FIELD = {'x': 44, 'y': 48, 'scale_x': 68, 'scale_y': 72, 'w': 76, 'h': 80}

# Full-screen layouts whose root pane stays as wide as the canvas.
KEEP_ROOT = {'AppMenuBG_00', 'PauseMenuBG_00', 'ShopMenuParasailBG_00', 'ShortCutBG_00', 'TitleMenuBG_00', 'EventFade_00',
             'EventFadeWipe_00', 'CameraShutter_00', 'PaAppPictureBookDetail_00', 'AppMenuOverlay_00'}

# Layouts whose markers the game places over a point in the world (the lock-on arrow, the name of the item or character
# in front of Link, enemy life bars and notices, speech balloons): the code moves a pane under the root to the target's
# projected position in the 1920x1080 grid, which spans the whole canvas. Under a scaled root that position would be
# scaled too, so the marker lands short of its target, toward the middle of the screen (at half the distance on 32:9).
# Their root keeps scale 1 and the scale goes one level down instead, to the panes listed here: ones the code does not
# move and no animation scales, so the markers keep their 16:9 proportions.
MARKER_ROOT = {
    'AttentionBalloon_00': ('C_Capture_00', 'N_InOut_00'),       # N_PosRoot_00 moves; N_InOut_00 animates y and alpha
    'AttentionLockOn_00': ('N_Offset_00',),                       # N_PosRoot_00 moves; N_Offset_00 animates y
    'EnemyInfo_00': ('Pa_EnemyLife_00', 'Pa_EnemyNotice_00'),     # the parts move; N_EnemyLifeArea_* stay screen-sized
    'BalloonMessage_00': (),   # the speech balloon part is pooled: its scale goes inside, see BALLOON_PART
    # The ability reticle (seen with Recall): N_App_00 moves to the target (a pane's own scale doesn't scale its
    # position); its children's scales are animated. The bow and throw pointers stay centred.
    'Pointer_00': ('N_App_00', 'N_Arrow_00', 'N_WeaponThrow_00'),
    # The Recall gauge ring: N_Trans_00 moves to the object and the code sets its scale by distance, so the scale goes
    # on the ring's pictures (mirrored, -1 as shipped; turned 0 or 180 degrees, so a scale on x stays undistorted).
    'ModorecoGauge_00': ('P_Smoke_00', 'P_Sh_00') + tuple(f'P_{p}{s}_00' for p in ('Base', 'Glow', 'Main', 'MainLight',
                                                                                 'BandLight') for s in 'LR'),
}

# Speech balloons are pooled: the game clones Pa_BalloonMessage_00 into Pa_BalloonMessage_%02d at run time, and the clones
# don't keep a scale set on the template part pane, so they drew at full canvas width. The scale goes on the part
# layout's top panes instead (their offset scaled with them, so they sit where a scaled root would put them); its
# animations only key alpha, visibility and N_Loop_00's y. (pane, x, y) as shipped.
BALLOON_PART = (('C_CaptureBase_00', 226.0, 20.0), ('N_InOut_00', 30.0, -10.0))

def hud_extent(k, hud_aspect):
    """(w_hud, right_hud) for the HUD: how far its edge moves out in a 1920-wide layout's own units (960 * (1 / kc - 1))
    and in the grid units of a root pane already scaled by k (960 * k * (1 / kc - 1)), where kc = (16/9) / C and C is
    the HUD's aspect: hud_aspect, never wider than the screen's 16/9 / k. None (or a cap that is not narrower than the
    screen) puts the HUD at the screen's edges: the same w and 960 * (1 - k) the screen itself uses. C = 16/9 gives
    (0, 0), the HUD in the middle 16:9 as shipped."""
    screen = (16 / 9) / k
    if hud_aspect is None or hud_aspect >= screen * 0.99: return 960 * (1 / k - 1), 960 * (1 - k)
    inner = 1 / ((16 / 9) / hud_aspect) - 1   # 1 / kc - 1
    return 960 * inner, 960 * k * inner

# The loading screen's map is a capture of the world map that the game draws as the 3 x 3 tiles of 840 units around the
# player's tile (measured with TOTK_DUMP at 3840x1080: nine 840x840 tile draws into the capture), so only 840 units
# either side of the player are certain to hold map; wider, the capture shows black beside the tiles where the player
# stands near a tile's edge. At 16:9 it is 1470 wide (the screen's 1920 less 450), its left edge 23 units past the
# screen's, and the side panel (a window, so its frame keeps its proportions at any width) covers its right 237 units.
LOADING_MAP_MAX = 1660

def loading_map(k):
    """(width, shift, panel width) of the loading screen's map capture and side panel for k = 16:9 over the aspect: the
    map as wide as the screen allows up to LOADING_MAP_MAX, its left edge where 16:9 has it relative to the screen's
    edge (shift: how far its centre moves from x -248), and the panel from the map's right part to the screen's edge."""
    width = min(1920 / k - 450, max(1470, LOADING_MAP_MAX))
    centre = -960 / k - 23 + width / 2
    panel = 960 / k - (centre + width / 2 - 237)
    return width, centre + 248, panel

def edits(k, hud_aspect):
    """(layout, pane, field, value) for the aspect: k = 16/9 over the aspect (the root's scale), w = how far a 1920-wide
    layout's edge moves out in its own units (960 * (1 / k - 1)). OFF moves a pane out of sight. hud_aspect: the
    widest aspect the HUD spreads over (None = the screen's, see hud_extent); w_hud and right_hud replace w and the
    root's x for the HUD panes below, everything else belongs to the screen and keeps w and k."""
    w, OFF = 960 * (1 / k - 1), 10000.0
    w_hud, right_hud = hud_extent(k, hud_aspect)
    wide = 1 / k
    out = [
        ('AppAlbum_00', 'N_FadeInOut_00', 'scale_x', k), ('AppAlbum_00', 'N_Open_01', 'scale_x', wide),
        *[('AppMap_00', f'N_BlurInOut_0{i}', 'scale_x', wide) for i in range(4)],
        # With the map as wide as the screen, the layer tabs go to its left edge and the time, temperature and
        # position to its right edge, as at 16:9 (neither position is animated; AppMap_00_MiniMap keys their visibility).
        ('AppMap_00', 'N_MiniMap_00', 'x', -w), ('AppMap_00', 'N_AllMapTime_00', 'x', w),
        # The map: the panes that cut it out and its black backing are 2250 wide, so under the 16:9 root the world map
        # ended short of the screen's sides and black bars showed there. They take the screen's width in the root's
        # units instead (a size, not a scale: the map inside keeps its proportions and more of it shows), and so do the
        # icon area and the shadow frame over it.
        *[('AppMap_00', pane, 'w', 2250 / k) for pane in ('N_Cut_00', 'N_Capture_00', 'Black8_01', 'N_Cut_01',
                                                          'P_MapCapture_00', 'N_Cut_02', 'N_IconArea_00', 'W_Shadow_00')],
        ('AppMenuOverlay_00', 'N_FadeInOut_00', 'scale_x', k), ('AppMenuOverlay_00', 'N_FadeInOut_01', 'scale_x', k),
        ('AppMenuOverlay_00', 'N_Icon_00', 'scale_x', k), ('AppMenuOverlay_00', 'N_TitleOne_01', 'scale_x', k),
        ('AppOpenDemoWindow_00', 'P_BG_00', 'scale_x', wide), ('AutoBuilder_00', 'N_BG_00', 'scale_x', wide),
        ('CameraPointer_00', 'N_InOutScope_00', 'scale_x', wide), ('CameraPointer_00', 'N_InOutScope_00', 'scale_y', wide),
        ('CameraPointer_00', 'N_Type_01', 'scale_x', k), ('CameraPointer_00', 'Pa_CameraFocus_00', 'scale_x', wide),
        ('CameraPointer_00', 'S_Scissor_00', 'scale_x', wide), ('CameraPointer_00', 'W_Shadow_01', 'scale_x', wide),
        ('CameraSystemWindow_00', 'N_AlbumCon_00', 'scale_x', k), ('CameraSystemWindow_00', 'N_InOut_00', 'scale_x', wide),
        ('CameraSystemWindow_00', 'Pa_BtnL_00', 'scale_x', k), ('CameraSystemWindow_00', 'Pa_BtnR_00', 'scale_x', k),
        ('CameraSystemWindow_00', 'T_Text_00', 'scale_x', k),
        ('ChallengeLog_00', 'C_CaptureUp_00', 'x', OFF), ('ChallengeLog_00', 'C_CaptureUp_01', 'x', OFF),
        ('GameOver_00', 'P_BG_00', 'scale_x', wide),
        # The loading screen: the map starts at the screen's left edge and the side panel ends at its right edge, each
        # unstretched. See loading_map for the widths.
        ('LoadingFade_00', 'N_Logo_00', 'x', w),
        ('LoadingFade_00', 'N_Status_00', 'x', w), ('LoadingFade_00', 'N_Tips_00', 'x', -w),
        ('LoadingFade_00', 'P_BG_00', 'scale_x', wide), ('LoadingFade_00', 'P_BG_01', 'scale_x', wide),
        ('LoadingFade_00', 'P_Grid_00', 'scale_x', wide), ('LoadingFade_00', 'P_Bar_00', 'scale_x', wide),
        *[('LoadingFade_00', pane, 'w', loading_map(k)[0]) for pane in ('C_CaptureMap_00', 'C_CaptureMap_01',
                                                                          'P_CaptureMap_00', 'P_CaptureMap_01')],
        ('LoadingFade_00', 'N_Map_00', 'x', -248 + loading_map(k)[1]),
        ('LoadingFade_00', 'W_SideBGDeco_00', 'x', 960 / k), ('LoadingFade_00', 'W_SideBGDeco_00', 'w', loading_map(k)[2]),
        ('LoadingFade_00', 'P_SideBGDeco_00', 'x', 960 / k),
        ('MessageLog_01', 'P_Capture_00', 'scale_x', wide), ('OwnedHorseList_00', 'N_BG_00', 'scale_x', wide),
        ('PaCommonBtnTitle_00', 'B_Hit_00', 'x', OFF), ('PaCommonBtnTitle_00', 'N_Cursor_00', 'x', OFF),
        ('PaLargeDungeonMap_00', 'P_BG_00', 'scale_x', wide), ('PaMessageBtn_00', 'B_Hit_00', 'x', OFF),
        ('PaRecipeCardList_00', 'P_BG_00', 'scale_x', wide),
        # The saving indicator follows the same selected HUD area as the other corner indicators.
        ('SaveLoadIcon_00', 'RootPane', 'x', -right_hud),
        ('ShopMenu_00', 'N_BG_00', 'scale_x', wide), ('StaffRoll_00', 'N_BG_00', 'scale_x', wide),
        *[e for pane, x, _ in BALLOON_PART for e in (('PaBalloonMessage_00', pane, 'scale_x', k),
                                                      ('PaBalloonMessage_00', pane, 'x', x * k))],
    ]
    # The Purah Pad's frame (map, album, ...): AppMenuOverlay_00 keeps a root as wide as the screen, so the stone and
    # light pieces at its left and right edges (x = -960 / 960, anchored at their outer side) were stretched with it.
    # They keep their own width at the edges.
    out += [('AppMenuOverlay_00', f'P_Frame{side}{part}', 'scale_x', k) for side in 'LR'
            for part in ('Core_00', 'AlbNrm_00', 'Light_00', 'EdgeFast_00', 'EdgeSlow_00', 'EdgeFastGlow_00',
                         'EdgeSlowGlow_00')]
    out += [('AppMenuOverlay_00', f'P_Frame{side}Dent_0{i}', 'scale_x', k) for side in 'LR' for i in (0, 1)]
    # Menus framed by two side decorations, a header and a background: the frame stays at the screen's edges.
    for layout, deco in (('PauseMenuOverlay_00', 'P_Deco{}_00'), ('SystemLoadList_00', 'P_Deco{}_00'),
                         ('SystemOption_00', 'P_Deco{}_00'), ('SystemSaveLoad_00', 'P_Deco{}_00')):
        out += [(layout, deco.format('L'), 'scale_x', k), (layout, deco.format('L'), 'x', -(675 + w) * k),
                (layout, deco.format('R'), 'scale_x', k), (layout, deco.format('R'), 'x', (737 + w) * k)]
        if layout == 'PauseMenuOverlay_00':
            out += [(layout, 'P_FooterBase_00', 'scale_x', wide), (layout, 'S_DecoScissor_00', 'scale_x', wide)]
        else:
            out += [(layout, 'A_Title_00', 'scale_x', k), (layout, 'N_Header_00', 'scale_x', wide),
                    (layout, 'N_SystemBG_00', 'scale_x', wide)]
    out += [('SystemActionGuide_00', 'A_Title_00', 'scale_x', k), ('SystemActionGuide_00', 'N_Header_00', 'scale_x', wide),
            ('SystemActionGuide_00', 'N_SystemBG_00', 'scale_x', wide),
            ('SystemActionGuide_00', 'P_DecoL_01', 'scale_x', k), ('SystemActionGuide_00', 'P_DecoL_01', 'x', -(675 + w) * k),
            ('SystemActionGuide_00', 'P_DecoL_02', 'scale_x', k), ('SystemActionGuide_00', 'P_DecoL_02', 'x', (675 + w) * k)]
    if hud_aspect is None or hud_aspect > 16 / 9:   # the HUD out to its area's edges; at 16:9 it stays as shipped
        out += [(name, 'RootPane', 'x', right_hud) for name in ('EnvironmentInfo_00', 'EventSkip_00', 'InstantTipsAppMenu_00',
                                                             'InstantTipsWithPict_00', 'InstantTips_00', 'NumDisplaySecond_00',
                                                             'NumDisplay_00', 'PickUpWin_00')]
        out += [('Location_00', 'N_Small_00', 'x', -(388 + w_hud)),
                ('PlayerStatus3D_00', 'N_ExtraStaminaTarget_01', 'x', -(745 + w_hud)),
                ('PlayerStatus_00', 'N_DevilDemoTargetC_00', 'x', -(284 + w_hud)),
                ('PlayerStatus_00', 'N_DevilDemoTargetLT_00', 'x', -(576 + w_hud)),
                ('PlayerStatus_00', 'N_HeartGaugeTargetLT_00', 'x', -(576 + w_hud)),
                ('PlayerStatus_00', 'N_HeartPos_00', 'x', -w_hud),
                ('PlayerStatus_00', 'Pa_CompanionLife_00', 'x', -(840 + w_hud))]
    return out

SYSTEM_MENUS = ('SystemLoadList_00', 'SystemOption_00', 'SystemSaveLoad_00')

def tall_edits(k):
    """(layout, pane, field, value) for a canvas narrower than 16:9: k = the aspect over 16/9 (the root's scale y),
    h = how far a 1080-high layout's edge moves out in its own units (540 * (1 / k - 1))."""
    h, tall = 540 * (1 / k - 1), 1 / k
    out = [('AppAlbum_00', 'N_FadeInOut_00', 'scale_y', k), ('AppAlbum_00', 'N_Open_01', 'scale_y', tall),
           *[('AppMenuOverlay_00', p, 'scale_y', k) for p in ('N_FadeInOut_00', 'N_FadeInOut_01', 'N_Icon_00',
                                                               'N_TitleOne_01')],
           ('CameraPointer_00', 'N_Type_01', 'scale_y', k),
           # The camera's "save to the album?" window: N_InOut_00 takes the screen's height (below), so the photo's
           # frame (N_AlbumPic_00) has the screen's shape, as the photo has. The compendium's square photos
           # (N_PictureBook_00) and the album's question and buttons (N_AlbumCon_00) keep their proportions, and the
           # question and the buttons move out by the frame's extra half height (319.5 of its 639).
           *[('CameraSystemWindow_00', p, 'scale_y', k) for p in ('N_PictureBook_00', 'N_AlbumCon_00')],
           ('CameraSystemWindow_00', 'T_TextAlbum_00', 'y', 380 + 319.5 * (tall - 1)),
           *[('CameraSystemWindow_00', p, 'y', -396 - 319.5 * (tall - 1)) for p in ('Pa_BtnL_01', 'Pa_BtnR_01')],
           *[('LoadingFade_00', p, 'scale_y', k) for p in ('Pa_IconPlayer_00', 'Pa_LargeDungeonMap_00',
                                                            'Pa_LargeDungeonMap_01', 'Pa_Map_00', 'Pa_Map_01')],
           *[('AppMap_00', f'N_BlurInOut_0{i}', 'scale_y', tall) for i in range(4)],
           # The map's capture, its cut, backing and shadow are 1080 high, the height of a 16:9 layout: they take the
           # screen's height, 1080 / k, so the map fills it instead of leaving black above and below (tall_anim
           # does the same for the keys of AppMap_00_MiniMap that hold 1080)
           *[('AppMap_00', pane, 'h', 1080 * tall) for pane in MAP_TALL + ('W_Shadow_00',)],
           # The translucent column behind the map's layer and floor tabs (N_MiniMap_00 > N_Tab_00 > N_BasePos_00) is
           # 1080 high as well: at 4:3 it ended 135 lines below the top bar and above the bottom one. Its animations key
           # only the shadow's alpha and N_BasePos_00's x, so the layout's height is the one drawn.
           *[('AppMap_00', pane, 'h', 1080 * tall) for pane in ('P_TabBaseSh_00', 'P_TabBase_00', 'P_TabBaseOverlay_00')],
           *[(layout, 'P_BG_00', 'scale_y', tall) for layout in ('AppOpenDemoWindow_00', 'GameOver_00', 'LoadingFade_00',
                                                                 'PaLargeDungeonMap_00', 'PaRecipeCardList_00')],
           ('LoadingFade_00', 'N_Base_00', 'scale_y', tall),
           *[(layout, 'N_BG_00', 'scale_y', tall) for layout in ('AutoBuilder_00', 'OwnedHorseList_00', 'ShopMenu_00',
                                                                 'StaffRoll_00')],
           *[('CameraPointer_00', p, 'scale_y', tall) for p in ('N_InOutScope_00', 'Pa_CameraFocus_00', 'S_Scissor_00',
                                                                 'W_Shadow_01')],
           ('CameraSystemWindow_00', 'N_InOut_00', 'scale_y', tall), ('MessageLog_01', 'P_Capture_00', 'scale_y', tall),
           *[(layout, 'N_SystemBG_00', 'scale_y', tall) for layout in ('SystemActionGuide_00',) + SYSTEM_MENUS],
           *[e for pane, _, y in BALLOON_PART for e in (('PaBalloonMessage_00', pane, 'scale_y', k),
                                                         ('PaBalloonMessage_00', pane, 'y', y * k))]]
    # The HUD at the screen's top and bottom edges instead of the middle 16:9
    out += [(name, 'RootPane', 'y', 540 * (1 - k)) for name in (
        'AppAlbum_00', 'AppPictureBook_00', 'ChallengeLog_00', 'Challenge_00', 'InstantTipsWithPict_00', 'InstantTips_00',
        'MiniGameTimer_00', 'NumDisplaySecond_00', 'NumDisplay_00', 'PickUpWin_00', 'PlayerStatus_00', 'Pouch_00',
        'ShopMenu_00', 'SystemActionGuide_00') + SYSTEM_MENUS]
    out += [(name, 'RootPane', 'y', -540 * (1 - k)) for name in (
        'CtrlGuide_00', 'DoCommand_00', 'EnvironmentInfo_00', 'HorseGauge_00', 'MessageDialog_00', 'MessageLog_01',
        'PauseMenuOverlay_00', 'SaveLoadIcon_00', 'TreasureFullShortCut_00',
        # the clock an inn's choices show (05:00) under MessageDialog_00's list: it stayed in the middle 16:9 and was
        # drawn over the list's last rows
        'Time_00')]
    out += [('AppAlbum_00', 'N_PicLoad_01', 'y', -540 * (1 - k)), ('AppMap_00', 'N_AllMapTime_00', 'y', -h),
            ('AppMenuOverlay_00', 'A_Align_00', 'y', -(505 + h)), ('AppMenuOverlay_00', 'Pa_GuideLeft_00', 'y', -(505 + h)),
            ('AppMenuOverlay_00', 'N_TitleTab_00', 'y', 491 + h),
            ('LoadingFade_00', 'N_Logo_00', 'y', -h), ('LoadingFade_00', 'N_Sage_00', 'y', -477 - 2 * h),
            ('LoadingFade_00', 'N_Status_00', 'y', h), ('LoadingFade_00', 'N_Tips_00', 'y', -(360 + h)),
            ('Location_00', 'N_Large_00', 'y', 270 + h), ('Location_00', 'N_Small_00', 'y', -(395 + h)),
            ('MessageLog_01', 'P_Capture_00', 'y', h),
            ('PaExtraStaminaGauge_00', 'N_BasePattern_00', 'y', h), ('PaExtraStaminaGauge_00', 'N_GaugeMainPattern_00', 'y', h),
            ('Pouch_00', 'N_Info_00', 'y', -h), ('Pouch_00', 'Pa_ExtraStamina_00', 'y', -h),
            ('ShopMenu_00', 'A_AlignGuide_00', 'y', -(477 + h)),
            *[(layout, 'N_SystemBG_00', 'y', -h) for layout in ('SystemActionGuide_00',) + SYSTEM_MENUS],
            ('SystemLoadList_00', 'Pa_Guide_00', 'y', -(474 + h)), ('SystemOption_00', 'A_Guide_00', 'y', -(474 + h))]
    return out

# BFLAN animation targets: FLPA (pane SRT) translate y, FLTS (texture SRT) scale y
FLPA_Y, FLTS_SY = 1, 4

def sarc_nodes(data):
    """(name, node offset, absolute start, end) of every SARC member, in SFAT order."""
    assert data[:4] == b'SARC' and data[6:8] == b'\xff\xfe'
    header, size, start = struct.unpack_from('<HxxII', data, 4)
    assert size == len(data) and data[header:header + 4] == b'SFAT'
    count = struct.unpack_from('<H', data, header + 6)[0]
    names = header + 12 + count * 16
    assert data[names:names + 4] == b'SFNT'
    names += 8
    out = []
    for i in range(count):
        node = header + 12 + i * 16
        _, attribute, lo, hi = struct.unpack_from('<4I', data, node)
        offset = names + (attribute & 0xffffff) * 4
        out.append((data[offset:data.index(0, offset, start)].decode(), node, start + lo, start + hi))
    return out


def sarc_members(data):
    """name -> (absolute start, end) of every SARC member."""
    return {name: (lo, hi) for name, _, lo, hi in sarc_nodes(data)}


def anim_keys(blarc, lo, pane, tag, target):
    """The absolute offsets of each key (frame, value, slope: 12 bytes) of the hermite curves of one pane, animation
    tag (b'FLPA', b'FLTS') and target in the BFLAN at blarc[lo:], one list per curve. Found by walking the pai1 section,
    so they hold in any version whose animation has that curve."""
    if blarc[lo:lo + 4] != b'FLAN': raise SystemExit(f'{lo:#x}: not a BFLAN')
    pos, out = lo + struct.unpack_from('<H', blarc, lo + 6)[0], []
    for _ in range(struct.unpack_from('<H', blarc, lo + 0x10)[0]):
        magic, size = bytes(blarc[pos:pos + 4]), struct.unpack_from('<I', blarc, pos + 4)[0]
        if magic == b'pai1':
            table = pos + struct.unpack_from('<I', blarc, pos + 16)[0]
            for e in range(struct.unpack_from('<H', blarc, pos + 14)[0]):
                eo = pos + struct.unpack_from('<I', blarc, table + 4 * e)[0]
                if bytes(blarc[eo:eo + 28]).split(b'\0')[0].decode() != pane: continue
                for t in range(blarc[eo + 28]):
                    to = eo + struct.unpack_from('<I', blarc, eo + 32 + 4 * t)[0]
                    if bytes(blarc[to:to + 4]) != tag: continue
                    for g in range(blarc[to + 4]):
                        go = to + struct.unpack_from('<I', blarc, to + 8 + 4 * g)[0]
                        if blarc[go + 1] != target: continue
                        if blarc[go + 2] != 2: raise SystemExit(f'{pane}: a {tag.decode()} curve that is not hermite')
                        keys = go + struct.unpack_from('<I', blarc, go + 8)[0]
                        out.append([keys + 12 * i for i in range(struct.unpack_from('<H', blarc, go + 4)[0])])
        pos += size
    return out

FLPA_SIZE_X = 8   # BFLAN FLPA target: the pane's width

# The map's panes that AppMap_00_MiniMap sizes: in the full map they hold the width 2250 in its keys (the minimap
# shrinks them), and the animation's keys win over the layout's size, so a wider screen still cut the map at 2250.
MAP_SIZED = ('N_IconArea_00', 'N_Cut_00', 'N_Capture_00', 'P_MapCapture_00', 'Black8_01', 'N_Cut_01', 'N_Cut_02')

# The map's panes that hold the 16:9 layout's height, 1080, in the layout and in the full map's keys of AppMap_00_MiniMap
MAP_TALL = ('N_Cut_00', 'N_Capture_00', 'P_MapCapture_00', 'Black8_01')
FLPA_SIZE_Y = 9   # BFLAN FLPA target: the pane's height

def wide_anim(blarc, members, k, changed):
    """The animation keys that hold the full map's width, for a canvas wider than 16:9: 2250 becomes 2250 / k, the
    screen's width in the 16:9 root's units plus the same margin, as edits() does for the layout's sizes."""
    member = 'anim/AppMap_00_MiniMap.bflan'
    if member not in members: raise SystemExit(f'AppMap_00_MiniMap: no animation {member} in the archive')
    lo = members[member][0]
    if blarc[lo:lo + 4] != b'FLAN': return   # tests/hud_layout_test.py's synthetic archive: fixed-offset keys only
    found = 0
    for pane in MAP_SIZED:
        for keys in anim_keys(blarc, lo, pane, b'FLPA', FLPA_SIZE_X):
            for key in keys:
                if abs(struct.unpack_from('<f', blarc, key + 4)[0] - 2250) < 1e-3:
                    struct.pack_into('<f', blarc, key + 4, 2250 / k); found += 1
    if found < len(MAP_SIZED): raise SystemExit(f'AppMap_00_MiniMap: {found} width keys of 2250, expected at least {len(MAP_SIZED)}')
    changed.add(member)

def loading_anim(blarc, members, k, changed):
    """The loading screen's map slides by 24 units when the bar comes in and goes out (LoadingFade_00_BarIn: x -278 to
    -302, BarOut: -302 to -326); the keys move with the map's centre (loading_map)."""
    shift = loading_map(k)[1]
    for name, shipped in (('LoadingFade_00_BarIn', (-278, -302)), ('LoadingFade_00_BarOut', (-302, -326))):
        member = f'anim/{name}.bflan'
        mini = members.get('anim/AppMap_00_MiniMap.bflan')
        if mini and blarc[mini[0]:mini[0] + 4] != b'FLAN': return   # tests/hud_layout_test.py's synthetic archive
        if member not in members: raise SystemExit(f'{name}: no animation {member} in the archive')
        lo = members[member][0]
        curves = anim_keys(blarc, lo, 'N_Map_00', b'FLPA', 0)
        keys = [key for curve in curves for key in curve]
        values = tuple(round(struct.unpack_from('<f', blarc, key + 4)[0], 3) for key in keys)
        if values != shipped: raise SystemExit(f'{name} N_Map_00 x: keys {values}, expected {shipped}')
        for key in keys: struct.pack_into('<f', blarc, key + 4, struct.unpack_from('<f', blarc, key + 4)[0] + shift)
        changed.add(member)

def tall_anim(blarc, members, k, changed):
    """The animation keys that hold positions or zooms on the screen's height, for a canvas narrower than 16:9."""
    h = 540 * (1 / k - 1)
    get = lambda at: struct.unpack_from('<f', blarc, at)[0]
    put = lambda at, v: struct.pack_into('<f', blarc, at, v)
    def anim(name):
        member = f'anim/{name}.bflan'
        if member not in members: raise SystemExit(f'{name}: no animation {member} in the archive')
        changed.add(member)
        return members[member][0]
    # The minimap's four cut panes slide in on straight lines from 0 at frame 0 to y -360, the bottom of a 16:9 layout
    # (hermite keys: the first one's slope is the end point); the end point moves with the screen's edge.
    lo = anim('AppMap_00_MiniMap')
    for pane in ('N_Cut_00', 'N_Cut_01', 'N_Cut_02', 'N_Cut_03'):
        curves = anim_keys(blarc, lo, pane, b'FLPA', FLPA_Y)
        if len(curves) != 1 or len(curves[0]) != 2: raise SystemExit(f'AppMap_00_MiniMap {pane}: {len(curves)} y curves')
        k0, k1 = curves[0]
        if not (get(k0) == 0 and get(k0 + 4) == 0 and abs(get(k0 + 8) + 360) < 1e-3 and get(k1) == 1 and
                abs(get(k1 + 4) + 360) < 1e-3 and get(k1 + 8) == 0):
            raise SystemExit(f'AppMap_00_MiniMap {pane}: not a line from 0 to y -360')
        put(k0 + 8, -(360 + h)), put(k1 + 4, -(360 + h))
    # The full map's height keys hold 1080 (the minimap shrinks the panes), and they win over the layout's sizes
    found = 0
    for pane in MAP_TALL:
        for keys in anim_keys(blarc, lo, pane, b'FLPA', FLPA_SIZE_Y):
            for key in keys:
                if abs(get(key + 4) - 1080) < 1e-3: put(key + 4, 1080 / k); found += 1
    if found < len(MAP_TALL): raise SystemExit(f'AppMap_00_MiniMap: {found} height keys of 1080, expected at least {len(MAP_TALL)}')
    # The large place name of a discovery holds its height (285, then 260) in flat keys; they move to the top edge.
    curves = anim_keys(blarc, anim('Location_00_IsDiscovery'), 'N_Large_00', b'FLPA', FLPA_Y)
    values = [get(key + 4) for keys in curves for key in keys]
    if len(curves) != 1 or values != [285, 285, 260]: raise SystemExit(f'Location_00_IsDiscovery N_Large_00: keys {values}')
    for key in curves[0]: put(key + 4, get(key + 4) + h)
    # The dragon's tears map icon zooms its picture to 1.08 and 1.28 in flat keys; on the stretched axis by 1 / k more.
    curves = anim_keys(blarc, anim('PaMapIconDragonTears_00_Zoom'), 'P_Geoglyph_00', b'FLTS', FLTS_SY)
    values = [round(get(key + 4), 4) for keys in curves for key in keys]
    if len(curves) != 1 or values != [1.08, 1.28]: raise SystemExit(f'PaMapIconDragonTears_00_Zoom P_Geoglyph_00: keys {values}')
    for key in curves[0]: put(key + 4, get(key + 4) / k)

def anim_edits(k, hud_aspect):
    """(animation, byte offset, value the game ships, new value): floats inside BFLAN key tables. hud_aspect as in
    edits."""
    w_hud, _ = hud_extent(k, hud_aspect)
    out = [('PaMapIconDragonTears_00_Zoom', 288, 1.08, 1.08 / k), ('PaMapIconDragonTears_00_Zoom', 300, 1.28, 1.28 / k)]
    if hud_aspect is None or hud_aspect > 16 / 9:   # the minimap's slide-in keys end at x 765, the right edge of a 16:9 layout
        out += [('AppMap_00_MiniMap', o, 765.0, 765 + w_hud) for o in (872, 880, 1628, 1636, 3264, 3272, 3468, 3476)]
    return out

def panes(blarc, lo, hi):
    """pane name -> absolute section offset, first occurrence, for the BFLYT at blarc[lo:hi]."""
    assert blarc[lo:lo + 4] == b'FLYT', 'not a BFLYT'
    head, count = struct.unpack_from('<H', blarc, lo + 6)[0], struct.unpack_from('<H', blarc, lo + 0x10)[0]
    pos, out = lo + head, {}
    for _ in range(count):
        magic, size = bytes(blarc[pos:pos + 4]), struct.unpack_from('<I', blarc, pos + 4)[0]
        if magic in PANE_MAGICS:
            out.setdefault(bytes(blarc[pos + 12:pos + 36]).split(b'\0')[0].decode(), pos)
        pos += size
    assert pos <= hi
    return out

def find_pane(found, layout, name):
    """The pane of that exact name (a version that renamed it stops the script)."""
    if name not in found: raise SystemExit(f'{layout}: no pane {name}')
    return found[name]

def apply(blarc, members, width, height, hud_aspect=None, skipped=None):
    """Edits blarc (bytearray) in place for a width x height canvas of another shape than 16:9. Returns the members it
    changed. hud_aspect (wider canvases): the widest aspect the HUD spreads over, centred on the screen (21:9 =
    21 / 9, 16:9 = 16 / 9); None, or one not narrower than the screen, puts it in the screen's corners. A taller canvas
    always has the HUD at the top and bottom edges.
    skipped (a list, for a mod's archive: make_romfs_patches.py --archive): an edit whose layout, pane or shipped value
    the archive does not have is left out and described in the list, instead of stopping the run. The mod changed that
    part, so it keeps the mod's value; every other part gets its edit."""
    if not all(isinstance(v, (int, float)) and math.isfinite(v) and v > 0 for v in (width, height)):
        raise ValueError('canvas dimensions must be positive and finite')
    if hud_aspect is not None:
        if not math.isfinite(hud_aspect) or hud_aspect < 16 / 9:
            raise ValueError('HUD aspect must be finite and at least 16:9')
        # Runtime treats caps within one percent of the canvas as full width.
        if hud_aspect >= width / height * 0.99: hud_aspect = None
    wide = width / height > 16 / 9
    k = (16 / 9) / (width / height) if wide else (width / height) / (16 / 9)
    assert k < 1, 'only for canvases of another shape than 16:9'
    root_scale = 'scale_x' if wide else 'scale_y'
    changed, layouts = set(), {}
    def stop(message):
        """A check that failed: stops the run for the game's archive, is listed and skipped for a mod's."""
        if skipped is None: raise SystemExit(message)
        skipped.append(message)
    unknown = sorted(n for n in KEEP_ROOT | MARKER_ROOT.keys() if f'blyt/{n}.bflyt' not in members)
    if unknown and skipped is None: raise SystemExit(f'KEEP_ROOT or MARKER_ROOT names no layout: {unknown}')
    def pane_offset(layout, pane):
        """The pane's section offset, or None (after stop) when the archive has no such layout or pane."""
        member = f'blyt/{layout}.bflyt'
        if member not in members: return stop(f'{layout}: no layout {member} in the archive')
        if member not in layouts: layouts[member] = panes(blarc, *members[member])
        if pane not in layouts[member]: return stop(f'{layout}: no pane {pane}')
        return layouts[member][pane]
    def mark(layout):
        changed.add(f'blyt/{layout}.bflyt')
    for member in sorted(m for m in members if m.startswith('blyt/') and m.endswith('.bflyt')):
        if member[5:-6] in KEEP_ROOT: continue
        if member[5:-6] in MARKER_ROOT:   # the root stays at 1, its listed panes take the scale
            layout = member[5:-6]
            found = []   # every pane is checked before any is written, so a mod's layout is edited whole or not at all
            for pane in ('RootPane',) + MARKER_ROOT[layout]:
                at = pane_offset(layout, pane)
                if at is None: break
                at += FIELD[root_scale]
                have = struct.unpack_from('<f', blarc, at)[0]
                if abs(abs(have) - 1.0) > 1e-3:
                    stop(f'{layout} {pane} {root_scale}: {have}, expected ±1.0')
                    break
                found.append((pane, at, have))
            else:
                for pane, at, have in found:
                    if pane != 'RootPane': struct.pack_into('<f', blarc, at, k * have)   # mirrored panes stay mirrored
                mark(layout)
            continue
        at = pane_offset(member[5:-6], 'RootPane')
        if at is None: continue
        at += FIELD[root_scale]
        have = struct.unpack_from('<f', blarc, at)[0]
        if abs(have - 1.0) > 1e-3:
            stop(f'{member[5:-6]} RootPane {root_scale}: {have}, expected 1.0')
            continue
        struct.pack_into('<f', blarc, at, k)
        mark(member[5:-6])
    # Every edit's value at k = 1 is the value the game ships (a scale of 1, the 16:9 position): checked before writing,
    # so a version with other numbers stops here instead of getting wrong positions. OFF moves a pane away: not checked.
    table = zip(edits(k, hud_aspect), edits(1.0, hud_aspect)) if wide else zip(tall_edits(k), tall_edits(1.0))
    for (layout, pane, field, value), (_, _, _, shipped) in table:
        at = pane_offset(layout, pane)
        if at is None: continue
        at += FIELD[field]
        have = struct.unpack_from('<f', blarc, at)[0]
        if value != 10000.0 and abs(have - shipped) > 1e-3:
            stop(f'{layout} {pane} {field}: {have}, expected {shipped}')
            continue
        struct.pack_into('<f', blarc, at, value)
        mark(layout)
    if not wide:
        if skipped is None:
            tall_anim(blarc, members, k, changed)
        else:   # all-or-nothing on a copy: a mod's animations that fail a check keep the mod's keys
            trial, trial_changed = bytearray(blarc), set()
            try:
                tall_anim(trial, members, k, trial_changed)
            except SystemExit as e:
                skipped.append(f'animations for a taller screen: {e}')
            else:
                blarc[:] = trial
                changed |= trial_changed
        return sorted(changed)
    for anim, offset, shipped, value in anim_edits(k, hud_aspect):
        member = f'anim/{anim}.bflan'
        if member not in members:
            stop(f'{anim}: no animation {member} in the archive')
            continue
        lo, hi = members[member]
        if offset + 4 > hi - lo:
            stop(f'{anim}: too short for +{offset}')
            continue
        have = struct.unpack_from('<f', blarc, lo + offset)[0]
        if abs(have - shipped) >= 1e-4:
            stop(f'{anim} +{offset}: {have}, expected {shipped}')
            continue
        struct.pack_into('<f', blarc, lo + offset, value); changed.add(member)
    wide_anim(blarc, members, k, changed)
    loading_anim(blarc, members, k, changed)
    return sorted(changed)
