  .globl _start
_start:
#ifdef WII
  mfspr 3,1011
  mtspr 1011,3
#endif
  lis 1,0x8080
  addi 1,1,-64
  mfmsr 3
  ori 3,3,0x2000
  mtmsr 3
  bl main
1: b 1b
