// --physics=N (ini physics=N): 0 as on the console, 1 realistic (default in release), 2 realistic and no driving aids, 3 no ABS either. What else belongs to 1 to 3 (tyre heat, rivals, penalties ...) is in drive.inc.
// Arcade races use the game's Standard mode unless the player changes it: there the player's tyres may carry 50 % more side and length force
// together (the friction circle, +0x68 of a wheel), the other cars 20 %, and grass or dirty tyres cost nothing. The game's Professional mode has none of that for the player, but leaves the other cars their 20 %. Realistic = Professional, and the same tyres for everybody.
// rt_car_setup is called by the game code just before a race car is built (0061E498). `blk` = the 13-byte driver block: [2] traction control, [3] stability aid (ASM), [4] ABS,
// [6] steering aid, [7] its strength, [8] professional physics, [10] grip loss off the track (0xFF = same as [8]). kind 0 = the player's car. Read when a race starts.
static uint32_t phys_level() { static uint32_t v = 99; if (v == 99) v = cmdline_opt("--physics"); return g_dbg.knob[11] ? g_dbg.knob[11] - 1 : v; }
void rt_crash_new(uint32_t car);
void rt_car_setup(uint8_t* m, uint32_t car, uint32_t set, uint32_t kind, uint32_t idx, uint32_t blk) {
    static volatile uint32_t n = 0; uint32_t lv = (rt_crash_new(car), phys_level()), was = ld8(m, blk + 8) | ld8(m, blk + 2) << 8 | ld8(m, blk + 3) << 16;
    st8(m, 0x0103E241u, lv ? 0 : 20);   // larger friction circle of the other cars in %
    if (lv) st8(m, blk + 8, 1);
    if (lv >= 3 && kind == 0) st8(m, blk + 4, 0);   // no ABS: the wheels lock
    if (lv >= 2 && kind == 0) { st8(m, blk + 2, 0); st8(m, blk + 3, 0); st8(m, blk + 6, 0); }
    if (kind == 0 && __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED) < 100) {
        rt_print("[PHYS] car "); rt_print_dec(idx); rt_print(" at "); rt_print_hex(car, 8); rt_print(" level "); rt_print_dec(lv); rt_print(", the game asked for professional "); rt_print_dec(was & 255);
        rt_print(" traction "); rt_print_dec(was >> 8 & 255); rt_print(" stability "); rt_print_dec(was >> 16); rt_print("\n");
    }
}
