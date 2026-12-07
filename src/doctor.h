/* doctor.h — lordos-bridge doctor: what each engine needs and whether this computer has it. */
#ifndef LB_DOCTOR_H
#define LB_DOCTOR_H
typedef struct { char area[16]; int ok; char text[640]; } LbCheck;
int lb_doctor(LbCheck *c, int max);      /* how many lines */
#endif
