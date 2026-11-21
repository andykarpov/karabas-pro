#!/bin/bash
# Host stand of the ISP (isp.c): avrdude -c stk500v1 over a pty writes and verifies a random
# 32 KB flash, an EEPROM and the fuses of a modelled ATmega328P (mock.c); then the dumps of the
# model are compared with the files. Mutations of isp.c must make it fail. ~10 s.
set -u
cd "$(dirname "$0")"
OUT=${OUT:-$(mktemp -d)}
SRC=../../src

run() { # $1 = isp.c to build, $2 = name
  cc -std=c11 -O1 -Wall -I include -I "$SRC" "$1" mock.c -o "$OUT/mock_$2" || return 2
  "$OUT/mock_$2" "$OUT/flash_$2.bin" "$OUT/ee_$2.bin" "$OUT/fuses_$2.txt" > "$OUT/pty_$2" &
  local pid=$!
  sleep 0.3
  local pty; pty=$(head -1 "$OUT/pty_$2")
  timeout 120 avrdude -q -q -c stk500v1 -P "$pty" -b 115200 -p m328p -e \
    -U flash:w:"$OUT/fw.bin":r -U eeprom:w:"$OUT/ee.bin":r \
    -U lfuse:w:0xFF:m -U hfuse:w:0xD7:m > "$OUT/avrdude_$2.log" 2>&1
  local rc=$?
  kill -TERM $pid; wait $pid 2>/dev/null
  [ $rc -eq 0 ] || return 1
  # avrdude falls back to byte writes after a failed page and still returns 0: any error counts
  grep -qi "error" "$OUT/avrdude_$2.log" && return 1
  cmp -s "$OUT/fw.bin" <(head -c 32768 "$OUT/flash_$2.bin") || return 1
  cmp -s "$OUT/ee.bin" "$OUT/ee_$2.bin" || return 1
  grep -q "lfuse=FF hfuse=D7 efuse=FF lock=FF errors=0" "$OUT/fuses_$2.txt" || return 1
  return 0
}

head -c 32768 /dev/urandom > "$OUT/fw.bin"
head -c 1024 /dev/urandom > "$OUT/ee.bin"

fail=0
if run "$SRC/isp.c" base; then echo "base: OK (write, verify, fuses)"
else echo "base: FAILED, see $OUT/avrdude_base.log $OUT/fuses_base.txt"; fail=1; fi

# mutations: each must be caught
mut() { # $1 name, $2 sed expression on isp.c
  sed "$2" "$SRC/isp.c" > "$OUT/isp_$1.c"
  if cmp -s "$SRC/isp.c" "$OUT/isp_$1.c"; then echo "mutation $1: did not apply"; fail=1; return; fi
  if run "$OUT/isp_$1.c" "$1"; then echo "mutation $1: NOT caught"; fail=1
  else echo "mutation $1: caught"; fi
}
mut no_last_commit   's/^  commit(page);$/  (void)page;/'
mut high_byte_lost   's/x + 1 < len ? s_buf\[x + 1\] : 0xFF/0xFF/'
mut page_mask        's/return (uint16_t)(word \& ~(words - 1));/return (uint16_t)(word \& ~(words \/ 2 - 1));/'
mut eeprom_word_addr 's/uint32_t start = s_here; \/\/ byte address$/uint32_t start = (uint32_t)s_here * 2;/'
mut miso_late        's/r = (uint8_t)((r << 1) | (gpio_get(PIN_ISP_MISO) ? 1 : 0));/r = (uint8_t)(r << 1);/'
mut no_oe            's/gpio_put(PIN_ISP_OE, 0);/gpio_put(PIN_ISP_OE, 1);/'

[ $fail -eq 0 ] && echo "ALL OK" || echo "FAILURES"
exit $fail
