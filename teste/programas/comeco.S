@ o que o console chama primeiro
.section .comeco, "ax"
.arm
.global _start
_start:
    bl principal
    svc 0x03
