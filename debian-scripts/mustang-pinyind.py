#!/usr/bin/env python3
"""Persistent Simplified Chinese libpinyin15 server for phosh-osk-stub pipe completer (v2).

Improvements over v1:
- Filters archaic GBK/Level-2 single-char noise (e.g. 疒 祢 禰 堄) behind common GB2312 Level-1 chars
- Keeps full-sentence & multi-char phrase matches (BEST_MATCH / PREDICTED) on top
- Detects non-Pinyin English words/URLs (parsed < len(key) or non-ASCII-alpha) and puts raw text first
- Supports multi-syllable prefix splitting and fast non-blocking Unix socket handling
"""
import ctypes
import os
import signal
import socket
import sys

SOCK_PATH = "/run/mustang-gui/pinyin.sock"
SYS_DIR = b"/usr/lib/aarch64-linux-gnu/libpinyin/data"
USER_DIR = b"/root/.local/share/mustang-pinyin"

SORT_BY_PHRASE_LENGTH_AND_PINYIN_LENGTH_AND_FREQUENCY = 0

lib = ctypes.CDLL("libpinyin.so.15")
lib.pinyin_init.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
lib.pinyin_init.restype = ctypes.c_void_p
lib.pinyin_set_options.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
lib.pinyin_set_options.restype = ctypes.c_bool
lib.pinyin_alloc_instance.argtypes = [ctypes.c_void_p]
lib.pinyin_alloc_instance.restype = ctypes.c_void_p
lib.pinyin_reset.argtypes = [ctypes.c_void_p]
lib.pinyin_reset.restype = ctypes.c_bool
lib.pinyin_parse_more_full_pinyins.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
lib.pinyin_parse_more_full_pinyins.restype = ctypes.c_size_t
lib.pinyin_guess_sentence.argtypes = [ctypes.c_void_p]
lib.pinyin_guess_sentence.restype = ctypes.c_bool
lib.pinyin_guess_candidates.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
lib.pinyin_guess_candidates.restype = ctypes.c_bool
lib.pinyin_get_sentence.argtypes = [ctypes.c_void_p, ctypes.c_uint8, ctypes.POINTER(ctypes.c_char_p)]
lib.pinyin_get_sentence.restype = ctypes.c_bool
lib.pinyin_get_n_candidate.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint)]
lib.pinyin_get_n_candidate.restype = ctypes.c_bool
lib.pinyin_get_candidate.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.POINTER(ctypes.c_void_p)]
lib.pinyin_get_candidate.restype = ctypes.c_bool
lib.pinyin_get_candidate_string.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_char_p)]
lib.pinyin_get_candidate_string.restype = ctypes.c_bool
lib.pinyin_get_candidate_type.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]
lib.pinyin_get_candidate_type.restype = ctypes.c_bool
lib.pinyin_free_instance.argtypes = [ctypes.c_void_p]
lib.pinyin_fini.argtypes = [ctypes.c_void_p]

os.makedirs(USER_DIR.decode(), exist_ok=True)
ctx = lib.pinyin_init(SYS_DIR, USER_DIR)
if not ctx:
    print("pinyin_init failed", file=sys.stderr)
    sys.exit(1)
lib.pinyin_set_options(ctx, 0x1F)
inst = lib.pinyin_alloc_instance(ctx)

running = True


def on_sig(s, f):
    global running
    running = False


signal.signal(signal.SIGTERM, on_sig)
signal.signal(signal.SIGINT, on_sig)


def is_gb2312_level1(s: str) -> bool:
    """Return True if every character in s is a common GB2312 Level-1 Simplified Chinese char."""
    if not s:
        return False
    try:
        raw = s.encode("gb2312")
    except UnicodeEncodeError:
        return False
    if len(raw) != len(s) * 2:
        return False
    for i in range(0, len(raw), 2):
        if not (0xB0 <= raw[i] <= 0xD7):
            return False
    return True


def visual_cjk_width(s: str) -> float:
    """Approximate visual width in CJK-character units (1 CJK = 1.0, 1 ASCII = 0.55)."""
    return sum(1.0 if ord(ch) > 127 else 0.55 for ch in s)


def max_candidates_for_width(candidates) -> int:
    """Pick candidate count so PosCompletionBar's homogeneous buttons never ellipsize phrases."""
    if not candidates:
        return 6
    # Check the widest of the top 2 primary candidates
    top_w = max(visual_cjk_width(c) for c in candidates[:2])
    if top_w >= 8.0:
        return 2
    if top_w >= 5.5:
        return 3
    if top_w >= 3.5:
        return 4
    if top_w >= 2.2:
        return 5
    return 6


def is_ascii_alpha(s: str) -> bool:
    return bool(s) and all("a" <= c <= "z" for c in s)


def lookup(raw: str):
    text = raw.strip()
    if not text:
        return []
    key = text.lower()
    if not is_ascii_alpha(key):
        return [text]

    lib.pinyin_reset(inst)
    parsed = lib.pinyin_parse_more_full_pinyins(inst, key.encode("ascii"))

    primary = []
    common_fallback = []
    rare_fallback = []
    seen = set()

    def add_to(bucket, s):
        if s and s not in seen:
            seen.add(s)
            bucket.append(s)

    # If the user typed non-pinyin English (e.g. "github", "https"), keep raw text first
    full_pinyin = (parsed == len(key))
    if not full_pinyin:
        add_to(primary, text)

    if parsed > 0:
        if lib.pinyin_guess_sentence(inst):
            sent = ctypes.c_char_p()
            if lib.pinyin_get_sentence(inst, 0, ctypes.byref(sent)) and sent.value:
                add_to(primary, sent.value.decode("utf-8", "ignore"))
        if lib.pinyin_guess_candidates(inst, 0, SORT_BY_PHRASE_LENGTH_AND_PINYIN_LENGTH_AND_FREQUENCY):
            n = ctypes.c_uint(0)
            lib.pinyin_get_n_candidate(inst, ctypes.byref(n))
            limit = min(n.value, 60)
            for i in range(limit):
                cand = ctypes.c_void_p()
                if not (lib.pinyin_get_candidate(inst, i, ctypes.byref(cand)) and cand.value):
                    continue
                cs = ctypes.c_char_p()
                if not (lib.pinyin_get_candidate_string(inst, cand, ctypes.byref(cs)) and cs.value):
                    continue
                s = cs.value.decode("utf-8", "ignore")
                if not s or s in seen:
                    continue
                ct = ctypes.c_int(0)
                lib.pinyin_get_candidate_type(inst, cand, ctypes.byref(ct))
                ctype = ct.value
                if ctype in (1, 7) or len(s) >= 2:
                    add_to(primary, s)
                elif is_gb2312_level1(s):
                    add_to(common_fallback, s)
                else:
                    add_to(rare_fallback, s)
                if len(primary) >= 5 and len(common_fallback) >= 6:
                    break

    max_n = max_candidates_for_width(primary)
    # Keep raw ASCII at the end only for short inputs or non-full-pinyin so long sentences stay wide
    want_raw_tail = (not full_pinyin) or (len(text) <= 8)
    cap_chinese = max_n - 1 if (want_raw_tail and text not in primary[:max_n]) else max_n

    out = primary[:cap_chinese]
    for s in common_fallback:
        if len(out) >= cap_chinese:
            break
        out.append(s)
    if len(out) < min(cap_chinese, 3):
        for s in rare_fallback:
            if len(out) >= min(cap_chinese, 3):
                break
            out.append(s)
    if want_raw_tail and text not in out and len(out) < max_n:
        out.append(text)
    return out[:max_n]


os.makedirs(os.path.dirname(SOCK_PATH), exist_ok=True)
if os.path.exists(SOCK_PATH):
    os.unlink(SOCK_PATH)
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(SOCK_PATH)
os.chmod(SOCK_PATH, 0o666)
srv.listen(16)
srv.settimeout(1.0)
print(f"mustang-pinyind v2: ready on {SOCK_PATH}", flush=True)

try:
    while running:
        try:
            conn, _ = srv.accept()
        except socket.timeout:
            continue
        except OSError:
            break
        try:
            conn.settimeout(0.3)
            data = conn.recv(512).decode("utf-8", "ignore")
            cands = lookup(data)
            conn.sendall(("\n".join(cands) + ("\n" if cands else "")).encode("utf-8"))
        except OSError:
            pass
        finally:
            conn.close()
finally:
    srv.close()
    if os.path.exists(SOCK_PATH):
        os.unlink(SOCK_PATH)
    lib.pinyin_free_instance(inst)
    lib.pinyin_fini(ctx)
