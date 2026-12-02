switch and tick cost C_sw = (2.792 + 1.416) x 1.25 = 5.260 us
blocking B = (max crit 834 cycles / 600.0 MHz + 1.416) x 1.25 = 3.508 us
capture handler, ready minus ISR, max over pilots = 0.625 us
p0: C = (305.083 + 1.416) x 1.25 + 2 C_sw = 393.643 us, T = D = 20000 us
p1: C = (704.917 + 1.416) x 1.25 + 2 C_sw = 893.435 us, T = D = 50000 us
p2: C = (1002.458 + 1.416) x 1.25 + 2 C_sw = 1265.362 us, T = D = 100000 us
ext: C = (102.667 + 1.416) x 1.25 + 2 C_sw + handler bound = 143.174 us, T = 10000 us, D = 227 us
p0: C = (305.083 + 1.416) x 1.25 + 2 C_sw = 393.643 us, T = D = 20000 us
p1: C = (704.917 + 1.416) x 1.25 + 2 C_sw = 893.435 us, T = D = 50000 us
