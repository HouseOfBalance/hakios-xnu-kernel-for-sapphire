/* Generated from the archived DTB by test_dt2.py. Simulation only. */
#define A610_ID 0x06010001u
#define A610_DTB_PROFILE {A610_ID,0x5900000,0x90000,0x59a0000,0x10000,0xb1,0x0,0x1,0x1,0x4}
enum { CLOCKS=12, GATES=9, ALL_CLOCKS=(1u<<CLOCKS)-1 };
static const unsigned clk_slot[CLOCKS]={0,1,2,3,4,5,6,7,3,4,6,8};
static const unsigned clk_order[CLOCKS]={7,2,4,9,11,0,1,3,5,6,8,10};
static const unsigned clk_requires[CLOCKS]={2708,2708,128,2708,128,2708,2708,0,2708,128,2708,128};
