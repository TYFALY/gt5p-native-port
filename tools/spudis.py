"""Minimal SPU disassembler for analysing GT5P's SPURS job binaries.
usage: python -I spudis.py <EMAIN.elf> <ea_hex> <size_hex> [ls_base_hex]"""
import struct, sys

RRR = {0x8: 'selb', 0xB: 'shufb', 0xC: 'mpya', 0xD: 'fnms', 0xE: 'fma', 0xF: 'fms'}
RI18 = {0x21: 'ila', 0x08: 'hbra', 0x09: 'hbrr'}
RI10 = {0x24: 'stqd', 0x34: 'lqd', 0x1C: 'ai', 0x1D: 'ahi', 0x0C: 'sfi', 0x0D: 'sfhi', 0x14: 'andi', 0x15: 'andhi',
        0x16: 'andbi', 0x04: 'ori', 0x05: 'orhi', 0x06: 'orbi', 0x44: 'xori', 0x45: 'xorhi', 0x46: 'xorbi',
        0x7C: 'ceqi', 0x7D: 'ceqhi', 0x7E: 'ceqbi', 0x4C: 'cgti', 0x4D: 'cgthi', 0x4E: 'cgtbi', 0x5C: 'clgti',
        0x5D: 'clgthi', 0x5E: 'clgtbi', 0x74: 'mpyi', 0x75: 'mpyui', 0x7F: 'heqi', 0x4F: 'hgti', 0x5F: 'hlgti'}
RI16 = {0x064: 'br', 0x060: 'bra', 0x066: 'brsl', 0x062: 'brasl', 0x042: 'brnz', 0x040: 'brz', 0x046: 'brhnz',
        0x044: 'brhz', 0x081: 'il', 0x083: 'ilh', 0x082: 'ilhu', 0x0C1: 'iohl', 0x065: 'fsmbi', 0x061: 'lqa',
        0x067: 'lqr', 0x041: 'stqa', 0x047: 'stqr'}
RI8 = {0x1D8: 'cflts', 0x1D9: 'cfltu', 0x1DA: 'csflt', 0x1DB: 'cuflt'}
RR = {0x0C0: 'a', 0x0C8: 'ah', 0x040: 'sf', 0x048: 'sfh', 0x0C2: 'cg', 0x042: 'bg', 0x340: 'addx', 0x341: 'sfx',
      0x342: 'cgx', 0x343: 'bgx', 0x3C4: 'mpy', 0x3CC: 'mpyu', 0x3C5: 'mpyh', 0x3C7: 'mpys', 0x3C6: 'mpyhh',
      0x346: 'mpyhha', 0x3CE: 'mpyhhu', 0x34E: 'mpyhhau', 0x2A5: 'clz', 0x2B4: 'cntb', 0x1B6: 'fsmb', 0x1B5: 'fsmh',
      0x1B4: 'fsm', 0x1B2: 'gbb', 0x1B1: 'gbh', 0x1B0: 'gb', 0x0D3: 'avgb', 0x053: 'absdb', 0x253: 'sumb',
      0x2B6: 'xsbh', 0x2AE: 'xshw', 0x2A6: 'xswd', 0x0C1: 'and', 0x2C1: 'andc', 0x041: 'or', 0x2C9: 'orc',
      0x1F0: 'orx', 0x241: 'xor', 0x0C9: 'nand', 0x049: 'nor', 0x249: 'eqv', 0x05F: 'shlh', 0x07F: 'shlhi',
      0x05B: 'shl', 0x07B: 'shli', 0x1DB: 'shlqbi', 0x1FB: 'shlqbii', 0x1DF: 'shlqby', 0x1FF: 'shlqbyi',
      0x1CF: 'shlqbybi', 0x05C: 'roth', 0x07C: 'rothi', 0x058: 'rot', 0x078: 'roti', 0x1DC: 'rotqby',
      0x1FC: 'rotqbyi', 0x1CC: 'rotqbybi', 0x1D8: 'rotqbi', 0x1F8: 'rotqbii', 0x05D: 'rothm', 0x07D: 'rothmi',
      0x059: 'rotm', 0x079: 'rotmi', 0x1DD: 'rotqmby', 0x1FD: 'rotqmbyi', 0x1CD: 'rotqmbybi', 0x1D9: 'rotqmbi',
      0x1F9: 'rotqmbii', 0x05E: 'rotmah', 0x07E: 'rotmahi', 0x05A: 'rotma', 0x07A: 'rotmai', 0x3D8: 'heq',
      0x258: 'hgt', 0x2D8: 'hlgt', 0x3D0: 'ceqb', 0x3C8: 'ceqh', 0x3C0: 'ceq', 0x250: 'cgtb', 0x248: 'cgth',
      0x240: 'cgt', 0x2D0: 'clgtb', 0x2C8: 'clgth', 0x2C0: 'clgt', 0x1A8: 'bi', 0x1AA: 'iret', 0x1AB: 'bisled',
      0x1A9: 'bisl', 0x128: 'biz', 0x129: 'binz', 0x12A: 'bihz', 0x12B: 'bihnz', 0x1AC: 'hbr', 0x1C4: 'lqx',
      0x144: 'stqx', 0x1F4: 'cbd', 0x1D4: 'cbx', 0x1F5: 'chd', 0x1D5: 'chx', 0x1F6: 'cwd', 0x1D6: 'cwx',
      0x1F7: 'cdd', 0x1D7: 'cdx', 0x2C4: 'fa', 0x2CC: 'dfa', 0x2C5: 'fs', 0x2CD: 'dfs', 0x2C6: 'fm', 0x2CE: 'dfm',
      0x35C: 'dfma', 0x35E: 'dfnms', 0x35D: 'dfms', 0x35F: 'dfnma', 0x1B8: 'frest', 0x1B9: 'frsqest', 0x3D4: 'fi',
      0x3B9: 'frds', 0x3B8: 'fesd', 0x3C3: 'dfceq', 0x3CB: 'dfcmeq', 0x2C3: 'dfcgt', 0x2CB: 'dfcmgt', 0x3BF: 'dftsv',
      0x3C2: 'fceq', 0x3CA: 'fcmeq', 0x2C2: 'fcgt', 0x2CA: 'fcmgt', 0x3BA: 'fscrwr', 0x398: 'fscrrd', 0x000: 'stop',
      0x140: 'stopd', 0x001: 'lnop', 0x201: 'nop', 0x002: 'sync', 0x003: 'dsync', 0x00C: 'mfspr', 0x10C: 'mtspr',
      0x00D: 'rdch', 0x00F: 'rchcnt', 0x10D: 'wrch', 0x3D5: 'mpyhhau?'}

def sx(v, b): return v - (1 << b) if v & (1 << (b - 1)) else v

def decode(w, pc):
    """returns (mnemonic, operands text, branch target or None, kind)"""
    rt, ra, rb = w & 127, (w >> 7) & 127, (w >> 14) & 127
    op4, op7, op8, op9, op10, op11 = w >> 28, w >> 25, w >> 24, w >> 23, w >> 22, w >> 21
    if op4 in RRR:
        rc = (w >> 21) & 127; rt4 = w & 127
        return RRR[op4], f'${(w >> 21) & 127},${ra},${rb},${rt4}' if False else f'$r{rc},$r{ra},$r{rb},$r{rt4}', None, 'rrr'
    if op7 in RI18:
        i18 = (w >> 7) & 0x3FFFF
        return RI18[op7], f'$r{rt},0x{i18:X}', None, 'ri18'
    if op8 in RI10:
        i10 = sx((w >> 14) & 0x3FF, 10)
        if RI10[op8] in ('lqd', 'stqd'): return RI10[op8], f'$r{rt},{i10 * 16}($r{ra})', None, 'ri10'
        return RI10[op8], f'$r{rt},$r{ra},{i10}', None, 'ri10'
    if op9 in RI16:
        i16 = sx((w >> 7) & 0xFFFF, 16); n = RI16[op9]
        if n in ('br', 'brsl', 'brnz', 'brz', 'brhnz', 'brhz', 'lqr', 'stqr'):
            t = (pc + i16 * 4) & 0x3FFFF; return n, f'$r{rt},0x{t:X}', t, 'rel'
        if n in ('bra', 'brasl', 'lqa', 'stqa'):
            t = (i16 * 4) & 0x3FFFF; return n, f'$r{rt},0x{t:X}', t, 'abs'
        return n, f'$r{rt},0x{(w >> 7) & 0xFFFF:X}', None, 'ri16'
    if op10 in RI8:
        return RI8[op10], f'$r{rt},$r{ra},{(w >> 14) & 0xFF}', None, 'ri8'
    if op11 in RR:
        n = RR[op11]
        if n in ('rdch', 'rchcnt'): return n, f'$r{rt},ch{ra}', None, 'ch'
        if n == 'wrch': return n, f'ch{ra},$r{rt}', None, 'ch'
        if n.endswith('i') and n not in ('bi', 'bisl', 'bisled', 'iret', 'fi'):
            return n, f'$r{rt},$r{ra},{sx(rb, 7)}', None, 'ri7'
        return n, f'$r{rt},$r{ra},$r{rb}', None, 'rr'
    return '.long', f'0x{w:08X}', None, 'bad'

def main():
    elf, ea, size = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
    base = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0
    d = open(elf, 'rb').read()
    off = ea - 0x10000 if ea < 0xF40000 else ea - 0xF40000 + 0xF30000
    for i in range(0, size, 4):
        w = struct.unpack_from('>I', d, off + i)[0]
        n, ops, _, _ = decode(w, base + i)
        print(f'{base + i:05X}: {w:08X}  {n:9} {ops}')

if __name__ == '__main__':
    main()
