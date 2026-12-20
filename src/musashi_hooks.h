/* Prototypes for the callbacks Musashi is configured to call (see Makefile). */
#ifndef MUSASHI_HOOKS_H
#define MUSASHI_HOOKS_H
int cpu_int_ack(int level);
void cpu_reset_instr(void);
void cpu_instr_hook(unsigned int pc);
#endif
