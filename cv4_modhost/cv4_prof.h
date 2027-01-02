/* cv4_prof.h - what the host is doing right now, for a profiler that looks in from
 * outside (tools/cv4prof): it finds g_cv4_prof_tag by its name in cv4_modhost.pdb and
 * reads it with each sample. Costs one store where the work changes.
 *
 * 0 other, 1 the rules (CvGame::update), 2 unit snapshot, 3 plot snapshot, 4 city snapshot,
 * 5 map snapshot, 6 the interface scripts and their snapshot, 7 asleep between steps,
 * 8 asking the engine and doing what the player did, 9 other scripts of the host,
 * 10 the mod's scripts called by the rules, 11 path finding for the rules. */
#ifndef CV4_PROF_H
#define CV4_PROF_H
#ifdef __cplusplus
extern "C" {
#endif
extern volatile int g_cv4_prof_tag;
#ifdef __cplusplus
}
/* For functions without __try. */
struct Cv4ProfTag {
    int was;
    explicit Cv4ProfTag(int t) : was(g_cv4_prof_tag) { g_cv4_prof_tag = t; }
    ~Cv4ProfTag() { g_cv4_prof_tag = was; }
};
#endif
#endif
