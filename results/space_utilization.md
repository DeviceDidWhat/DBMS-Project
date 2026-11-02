Student table: 17813 records, 91 to 108 bytes long (average 98.7), 1759011 bytes of data. Page size 4096 bytes.

| Scheme | Max record length | Records / page | Pages | Truncated records | Bytes lost | Data stored (bytes) | Overhead (bytes) | Wasted (bytes) | Space utilization |
|---|---|---|---|---|---|---|---|---|---|
| slotted (variable) | variable | ~39 | 453 | 0 | 0 | 1759011 | 74876 | 21601 | 94.80 % |
| static (fixed) | 64 | 63 | 283 | 17813 | 618979 | 1140032 | 4528 | 14608 | 98.35 % |
| static (fixed) | 96 | 42 | 425 | 14321 | 51785 | 1707226 | 5950 | 27624 | 98.07 % |
| static (fixed) | 100 | 40 | 446 | 5749 | 10461 | 1748550 | 5798 | 72468 | 95.72 % |
| static (fixed) | 108 | 37 | 482 | 0 | 0 | 1759011 | 6266 | 208995 | 89.10 % |
| static (fixed) | 128 | 31 | 575 | 0 | 0 | 1759011 | 6900 | 589289 | 74.69 % |
| static (fixed) | 160 | 25 | 713 | 0 | 0 | 1759011 | 8556 | 1152881 | 60.23 % |
| static (fixed) | 200 | 20 | 891 | 0 | 0 | 1759011 | 9801 | 1880724 | 48.20 % |
| static (fixed) | 256 | 15 | 1188 | 0 | 0 | 1759011 | 11880 | 3095157 | 36.15 % |

After deleting 1 out of every 3 records (records 0, k, 2k, ...) and inserting them again:

| Scheme | Max record length | Pages (loaded) | Utilization | Pages (after delete) | Utilization | Pages (after re-insert) | Utilization | Insert time (ms) | Scan time (ms) | Pages read by scan |
|---|---|---|---|---|---|---|---|---|---|---|
| slotted (variable) | variable | 453 | 94.80 % | 453 | 63.19 % | 454 | 94.59 % | 2.3 | 1.1 | 453 |
| static (fixed) | 64 | 283 | 98.35 % | 283 | 65.56 % | 283 | 98.35 % | 1.9 | 1.3 | 283 |
| static (fixed) | 96 | 425 | 98.07 % | 425 | 65.38 % | 425 | 98.07 % | 2.2 | 1.6 | 425 |
| static (fixed) | 100 | 446 | 95.72 % | 446 | 63.81 % | 446 | 95.72 % | 3.0 | 1.5 | 446 |
| static (fixed) | 108 | 482 | 89.10 % | 482 | 59.39 % | 482 | 89.10 % | 2.6 | 2.1 | 482 |
| static (fixed) | 128 | 575 | 74.69 % | 575 | 49.79 % | 575 | 74.69 % | 2.7 | 1.6 | 575 |
| static (fixed) | 160 | 713 | 60.23 % | 713 | 40.15 % | 713 | 60.23 % | 3.9 | 2.6 | 713 |
| static (fixed) | 200 | 891 | 48.20 % | 891 | 32.13 % | 891 | 48.20 % | 4.0 | 2.2 | 891 |
| static (fixed) | 256 | 1188 | 36.15 % | 1188 | 24.10 % | 1188 | 36.15 % | 4.9 | 2.7 | 1188 |
