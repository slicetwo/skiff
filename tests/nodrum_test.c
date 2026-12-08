/* (mutable-seq ms13) the unit build: no DRUM (DRUM sounds load as DRUM-X), no SLICE */
#define main hostsim_main
#include "hostsim.c"
#undef main
#define PROJ_HOST 1
#include "../firmware/src/project.c"
static project_t q;
int main(void)
{
    uint32_t i; int ok = 1;
    memset(&q, 0, sizeof q);
    for (i = 0; i < NTRK; i++) q.t[i].engine = ENGI_PHYS;
    q.t[3].engine = ENGI_DRUM; q.t[3].preset = 5; q.t[3].user = 3; q.t[3].p[P_LEVEL] = 77; q.t[3].p[P_E0] = 99;
    proj_nodrum(&q);
    ok &= q.t[3].engine == ENGI_DRUMX && q.t[3].preset == 0 && q.t[3].user == 0 && q.t[3].p[P_LEVEL] == 77;
    for (i = 0; i < 8; i++) ok &= q.t[3].p[P_E0 + i] == ENGINES[ENGI_DRUMX]->presets[0].e[i];
    ok &= q.t[0].engine == ENGI_PHYS && q.sum == proj_sum(&q);
    ok &= !eng_ok(ENGI_DRUM) && eng_ok(ENGI_DRUMX) && !eng_ok(ENGI_SLICE) && trk_def_engine(3) == ENGI_DRUMX && trk_def_engine(5) == ENGI_DRUMX;
    for (i = 0; i < NENG_SHOWN; i++) ok &= ENGINE_ORDER[i] != ENGI_DRUM && ENGINE_ORDER[i] != ENGI_SLICE;
    printf("nodrum %s (shown %u)\n", ok ? "ok" : "FAIL", (unsigned)NENG_SHOWN);
    return !ok;
}
