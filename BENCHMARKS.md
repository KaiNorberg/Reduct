## Benchmarks

The included results were automatically generated using the `run_bench.sh` script, all benchmarks can be found in `bench/`.

All benchmarks were performed on the following system:

- **Timestamp:** `Mon Dec 14 12:00:16 AM CET 2026`
- **CPU:** `AMD Ryzen 5 3600X 6-Core Processor`
- **OS:** `Fedora Linux 45 (Workstation Edition)`
- **Kernel:** `7.3.6-300.fc45.x86_64`
- **Reduct:** `Reduct 6.0.1+b16ed88`
- **Hyperfine:** `hyperfine 1.20.0`
- **Heaptrack:** `heaptrack 1.5.0`
- **Lua:** `Lua 5.5.1  Copyright (C) 1994-2026 Lua.org, PUC-Rio`
- **LuaJIT:** `LuaJIT 2.1.1767980792 -- Copyright (C) 2005-2026 Mike Pall. https://luajit.org/`
- **Python:** `Python 3.15.2`
- **Janet:** `Janet 1.41.1-meson`

### brainfuck

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 1.6 ± 0.1 | 1.4 | 2.7 | 2.02 ± 0.20 |
| `reduct (-O3)` | 7.2 ± 0.3 | 6.6 | 10.4 | 9.17 ± 0.71 |
| `lua` | 1.0 ± 0.1 | 0.9 | 1.7 | 1.29 ± 0.10 |
| `luajit (jit)` | 0.9 ± 0.1 | 0.8 | 4.0 | 1.13 ± 0.13 |
| `luajit (int)` | 0.8 ± 0.0 | 0.7 | 1.6 | 1.00 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 272.40K |
| `reduct (-O3)` | 2.03M |
| `lua` | 103.14K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |

---

### fib35

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 393.6 ± 3.3 | 389.8 | 400.5 | 3.32 ± 0.08 |
| `reduct (-O3)` | 207.5 ± 27.8 | 152.0 | 246.5 | 1.75 ± 0.24 |
| `lua` | 745.4 ± 34.4 | 706.5 | 785.3 | 6.29 ± 0.32 |
| `luajit (jit)` | 118.4 ± 2.5 | 115.5 | 125.7 | 1.00 |
| `luajit (int)` | 470.5 ± 25.4 | 432.3 | 489.6 | 3.97 ± 0.23 |
| `python3` | 1089.6 ± 13.1 | 1072.6 | 1119.7 | 9.20 ± 0.22 |
| `janet` | 1458.3 ± 36.9 | 1388.0 | 1488.4 | 12.31 ± 0.41 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 138.21K |
| `reduct (-O3)` | 409.52K |
| `lua` | 99.60K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |
| `python3` | 1.79M |
| `janet` | 1.11M |

---

### fib65

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 1.1 ± 0.1 | 1.0 | 2.2 | 1.57 ± 0.17 |
| `reduct (-O3)` | 1.1 ± 0.1 | 1.0 | 3.8 | 1.60 ± 0.21 |
| `lua` | 0.9 ± 0.0 | 0.8 | 1.3 | 1.26 ± 0.09 |
| `luajit (jit)` | 0.7 ± 0.0 | 0.7 | 1.1 | 1.01 ± 0.07 |
| `luajit (int)` | 0.7 ± 0.0 | 0.6 | 1.3 | 1.00 |
| `python3` | 10.2 ± 0.1 | 10.1 | 11.0 | 14.50 ± 0.74 |
| `janet` | 2.7 ± 0.1 | 2.6 | 3.4 | 3.87 ± 0.21 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 137.63K |
| `reduct (-O3)` | 141.74K |
| `lua` | 99.02K |
| `luajit (jit)` | 78.30K |
| `luajit (int)` | 78.30K |
| `python3` | 1.79M |
| `janet` | 1.11M |

---

### fizzbuzz

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 3.1 ± 0.1 | 2.9 | 3.9 | 2.36 ± 0.13 |
| `reduct (-O3)` | 3.2 ± 0.1 | 3.0 | 4.6 | 2.45 ± 0.14 |
| `lua` | 5.7 ± 0.1 | 5.6 | 6.3 | 4.38 ± 0.22 |
| `luajit (jit)` | 1.4 ± 0.1 | 1.3 | 1.8 | 1.08 ± 0.07 |
| `luajit (int)` | 1.3 ± 0.1 | 1.2 | 2.0 | 1.00 |
| `janet` | 8.4 ± 0.2 | 8.0 | 9.3 | 6.41 ± 0.32 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 148.61K |
| `reduct (-O3)` | 241.01K |
| `lua` | 103.03K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |
| `janet` | 1.26M |

---

### mandelbrot_map

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 72.1 ± 2.5 | 67.2 | 78.6 | 1.12 ± 0.05 |
| `reduct (-O3)` | 64.1 ± 2.1 | 60.5 | 70.9 | 1.00 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 347.83K |
| `reduct (-O3)` | 446.95K |

---

### mandelbrot

| Command | Mean [ms] | Min [ms] | Max [ms] | Relative |
|:---|---:|---:|---:|---:|
| `reduct (-O2)` | 288.9 ± 4.3 | 284.5 | 294.9 | 16.43 ± 0.26 |
| `reduct (-O3)` | 246.8 ± 7.8 | 241.9 | 270.2 | 14.03 ± 0.45 |
| `lua` | 222.5 ± 4.3 | 216.6 | 230.2 | 12.65 ± 0.26 |
| `luajit (jit)` | 17.6 ± 0.1 | 17.4 | 18.0 | 1.00 |
| `luajit (int)` | 125.0 ± 1.9 | 123.4 | 130.7 | 7.11 ± 0.12 |

##### Memory Usage

| Command | Peak Memory |
|:---|---:|
| `reduct (-O2)` | 236.08K |
| `reduct (-O3)` | 435.49K |
| `lua` | 109.94K |
| `luajit (jit)` | 78.38K |
| `luajit (int)` | 78.30K |

---

