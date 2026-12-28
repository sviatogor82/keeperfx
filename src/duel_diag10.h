#ifndef KFX_DUEL_DIAG10_H
#define KFX_DUEL_DIAG10_H
#ifdef __cplusplus
extern "C" {
#endif
struct Thing;
int duel_diag10_enabled(void);
void duel_diag10_event(const char *event, const struct Thing *thing, long a, long b, long c, long d);
#ifdef __cplusplus
}
#endif
#endif
