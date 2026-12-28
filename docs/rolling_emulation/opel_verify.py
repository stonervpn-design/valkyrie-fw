#!/usr/bin/env python3
# Scalar port of the Fiat/Opel Hitag2 BCM authenticator (from fiat_sat.py z3_f/add_trace).
# Verifies the recovered key reproduces the captured auths and computes forward (rolled) frames.
MASK48 = 0xFFFFFFFFFFFF
LFSR_MASK = (0xb3 << 40) | (0x80 << 32) | (0x83 << 24) | (0x22 << 16) | (0x00 << 8) | 0x73

def f(s):
    def i4(p3, p2, p1, p0):
        return (((s >> p3) & 1) << 3) | (((s >> p2) & 1) << 2) | (((s >> p1) & 1) << 1) | ((s >> p0) & 1)
    g0 = (0x2c79 >> i4(41, 42, 44, 45)) & 1
    g1 = (0x6671 >> i4(32, 33, 35, 39)) & 1
    g2 = (0x6671 >> i4(21, 24, 26, 30)) & 1
    g3 = (0x6671 >> i4(14, 16, 18, 19)) & 1
    g4 = (0x2c79 >> i4(1, 3, 4, 13)) & 1
    group = (g4 << 4) | (g3 << 3) | (g2 << 2) | (g1 << 1) | g0
    return (0x7907287b >> group) & 1

def parity(s):
    v = 0
    for p in range(48):
        if (LFSR_MASK >> p) & 1:
            v ^= (s >> p) & 1
    return v

def compute_auth(uid, iv, Kc):
    s = ((uid << 16) | (Kc >> 32)) & MASK48
    for i in range(32):
        kb = (Kc >> (31 - i)) & 1
        ib = (iv >> (31 - i)) & 1
        s = ((s << 1) & MASK48) | (kb ^ ib ^ f(s))
    ks = 0
    for i in range(32):
        ks = (ks << 1) | f(s)
        s = ((s << 1) & MASK48) | parity(s)
    return ks

UID = 0x468F5D25
Kc  = 0xA84FA8A09056  # recovered 48-bit key (fiat key bytes A8 A0 90 56 A8 4F)
BTN = 1
caps = [(0x053, 0x7098622B), (0x054, 0x36B39A4E), (0x056, 0xBEB334C5),
        (0x058, 0x38A23717), (0x059, 0x388857FF)]

print("== verify recovered key against 5 captured frames ==")
ok = True
for ctrl, exp in caps:
    iv = ((ctrl & 0x3FF) << 4) | (BTN & 0xF)
    got = compute_auth(UID, iv, Kc)
    mark = "OK" if got == exp else "MISMATCH"
    if got != exp:
        ok = False
    print(f"  ctrl=0x{ctrl:03X} iv=0x{iv:04X}  expected={exp:08X}  computed={got:08X}  [{mark}]")
print(f"ALL 5 MATCH: {ok}")

print("\n== forward (rolled) frames the fiat_v1 encoder would emit next ==")
for ctrl in (0x05A, 0x05B, 0x05C):
    iv = ((ctrl & 0x3FF) << 4) | (BTN & 0xF)
    print(f"  ctrl=0x{ctrl:03X} iv=0x{iv:04X}  auth={compute_auth(UID, iv, Kc):08X}")
