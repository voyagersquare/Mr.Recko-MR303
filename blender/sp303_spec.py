"""
Single source of truth for BOSS SP-303 Dr. Sample physical & UI layout.
All coordinates are normalized [0..1] in top-left image space (matching Screenshot_(391).png).
Real unit dimensions: 170 mm (W) x 241 mm (D) x 67 mm (H).
"""

CANVAS_W = 1000
CANVAS_H = 1440

# Normalized bounding boxes: (cx, cy, w, h)
KNOBS = [
    {"id": "KNOB_VOLUME", "label": "VOLUME",     "cx": 0.207, "cy": 0.178, "r": 0.076, "style": "volume"},
    {"id": "KNOB_CTRL1",  "label": "CTRL 1",     "cx": 0.402, "cy": 0.178, "r": 0.076, "style": "ctrl"},
    {"id": "KNOB_CTRL2",  "label": "CTRL 2",     "cx": 0.591, "cy": 0.178, "r": 0.076, "style": "ctrl"},
    {"id": "KNOB_CTRL3",  "label": "CTRL 3/MFX", "cx": 0.778, "cy": 0.178, "r": 0.076, "style": "ctrl"},
]

PEAK_LED = {"id": "LED_PEAK", "cx": 0.684, "cy": 0.226, "r": 0.0085}

DISPLAY_RECT = {"x0": 0.128, "y0": 0.284, "x1": 0.354, "y1": 0.360}

# All 23 illuminated rubber function/FX/bank buttons + 10 large pads = 33 controls
# Each entry: id, lines (text on rubber cap), cx, cy, w, h, kind, dark_cap (for EXT SOURCE)
CONTROLS = [
    # DSP EFFECTS (6)
    {"id": "BTN_FILTER_DRIVE", "lines": ["FILTER", "+DRIVE"],  "cx": 0.438, "cy": 0.296, "w": 0.085, "h": 0.032, "kind": "fx"},
    {"id": "BTN_PITCH",        "lines": ["PITCH"],             "cx": 0.548, "cy": 0.296, "w": 0.085, "h": 0.032, "kind": "fx"},
    {"id": "BTN_DELAY",        "lines": ["DELAY"],             "cx": 0.659, "cy": 0.296, "w": 0.085, "h": 0.032, "kind": "fx"},
    {"id": "BTN_MFX",          "lines": ["MFX"],               "cx": 0.438, "cy": 0.344, "w": 0.085, "h": 0.032, "kind": "fx"},
    {"id": "BTN_VINYL_SIM",    "lines": ["VINYL", "SIM"],      "cx": 0.548, "cy": 0.344, "w": 0.085, "h": 0.032, "kind": "fx"},
    {"id": "BTN_ISOLATOR",     "lines": ["ISOLATOR"],          "cx": 0.659, "cy": 0.344, "w": 0.085, "h": 0.032, "kind": "fx"},

    # SAMPLE EDIT (2)
    {"id": "BTN_START_END",    "lines": ["START/END", "/LEVEL"], "cx": 0.797, "cy": 0.296, "w": 0.085, "h": 0.032, "kind": "edit"},
    {"id": "BTN_TIME_BPM",     "lines": ["TIME/", "BPM"],        "cx": 0.797, "cy": 0.344, "w": 0.085, "h": 0.032, "kind": "edit"},

    # PATTERN SEQUENCER + TAP TEMPO (4)
    {"id": "BTN_PATTERN_SEL",  "lines": ["PATTERN", "SELECT"], "cx": 0.383, "cy": 0.478, "w": 0.084, "h": 0.031, "kind": "seq"},
    {"id": "BTN_LENGTH",       "lines": ["LENGTH"],            "cx": 0.549, "cy": 0.478, "w": 0.084, "h": 0.031, "kind": "seq"},
    {"id": "BTN_QUANTIZE",     "lines": ["QUANTIZE"],          "cx": 0.660, "cy": 0.478, "w": 0.084, "h": 0.031, "kind": "seq"},
    {"id": "BTN_TAP_TEMPO",    "lines": ["TAP", "TEMPO"],      "cx": 0.827, "cy": 0.478, "w": 0.084, "h": 0.031, "kind": "seq"},

    # SAMPLE MODE ROW (7)
    {"id": "BTN_CANCEL",       "lines": ["CANCEL"],            "cx": 0.162, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_REMAIN",       "lines": ["REMAIN"],            "cx": 0.273, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_LONG_LOFI",    "lines": ["LONG/", "LO-FI"],    "cx": 0.383, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_STEREO",       "lines": ["STEREO"],            "cx": 0.493, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_GATE",         "lines": ["GATE"],              "cx": 0.604, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_LOOP",         "lines": ["LOOP"],              "cx": 0.715, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},
    {"id": "BTN_REVERSE",      "lines": ["REVERSE"],           "cx": 0.827, "cy": 0.562, "w": 0.084, "h": 0.028, "kind": "mode"},

    # SAMPLING + MARK + BANK ROW (8)
    {"id": "BTN_DEL",          "lines": ["DEL"],               "cx": 0.162, "cy": 0.626, "w": 0.072, "h": 0.037, "kind": "samp"},
    {"id": "BTN_REC",          "lines": ["REC"],               "cx": 0.273, "cy": 0.626, "w": 0.088, "h": 0.038, "kind": "rec"},
    {"id": "BTN_RESAMPLE",     "lines": ["RE-", "SAMPLE"],     "cx": 0.383, "cy": 0.626, "w": 0.084, "h": 0.037, "kind": "samp"},
    {"id": "BTN_MARK",         "lines": ["MARK"],              "cx": 0.494, "cy": 0.626, "w": 0.085, "h": 0.037, "kind": "samp"},
    {"id": "BTN_BANK_A",       "lines": ["A"],                 "cx": 0.592, "cy": 0.626, "w": 0.060, "h": 0.036, "kind": "bank"},
    {"id": "BTN_BANK_B",       "lines": ["B"],                 "cx": 0.673, "cy": 0.626, "w": 0.060, "h": 0.036, "kind": "bank"},
    {"id": "BTN_BANK_C",       "lines": ["C"],                 "cx": 0.758, "cy": 0.626, "w": 0.060, "h": 0.036, "kind": "bank"},
    {"id": "BTN_BANK_D",       "lines": ["D"],                 "cx": 0.840, "cy": 0.626, "w": 0.060, "h": 0.036, "kind": "bank"},

    # MAIN PADS (10)
    {"id": "PAD_1",            "lines": ["1"],                 "cx": 0.180, "cy": 0.718, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_2",            "lines": ["2"],                 "cx": 0.338, "cy": 0.718, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_3",            "lines": ["3"],                 "cx": 0.494, "cy": 0.718, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_4",            "lines": ["4"],                 "cx": 0.651, "cy": 0.718, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_HOLD",         "lines": ["HOLD"],              "cx": 0.808, "cy": 0.718, "w": 0.122, "h": 0.070, "kind": "hold"},

    {"id": "PAD_5",            "lines": ["5"],                 "cx": 0.180, "cy": 0.818, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_6",            "lines": ["6"],                 "cx": 0.338, "cy": 0.818, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_7",            "lines": ["7"],                 "cx": 0.494, "cy": 0.818, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_8",            "lines": ["8"],                 "cx": 0.651, "cy": 0.818, "w": 0.122, "h": 0.070, "kind": "pad"},
    {"id": "PAD_EXT_SOURCE",   "lines": ["EXT", "SOURCE"],     "cx": 0.808, "cy": 0.818, "w": 0.122, "h": 0.070, "kind": "ext"},
]

# Secondary interactive hardware controls on top/bottom bezel
EXTRA_CONTROLS = [
    {"id": "SW_POWER",     "cx": 0.735, "cy": 0.025, "w": 0.110, "h": 0.032},
    {"id": "KNOB_MIC_LVL", "cx": 0.728, "cy": 0.945, "w": 0.090, "h": 0.040},
    {"id": "SLOT_CARD",    "cx": 0.415, "cy": 0.942, "w": 0.340, "h": 0.042},
]

MFX_LIST_COLS = [
    ["1 REVERB", "2 TAPE ECHO", "3 CHORUS", "4 FLANGER"],
    ["5 PHASER", "6 TREMOLO/PAN", "7 DISTORTION", "8 OVERDRIVE"],
    ["9 FUZZ", "10 WAH", "11 OCTAVE", "12 COMP"],
    ["13 EQUALIZER", "14 LO-FI", "15 NOISE GEN", "16 RADIO TUNING"],
    ["17 SLICER", "18 RING MOD", "19 CHROMATIC PS", "20 VOICE TRANS."],
    ["21 C.CANCELER"],
]
