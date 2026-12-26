#!/bin/bash
# Проходит мастер первого входа (имя и логин test) и закрывает окно приветствия.
q() { python3 "$(dirname "$0")/q.py" "$@"; }
for i in 1 2; do q key ret; sleep 1.2; done
q type test; q key tab; q type test
for i in 1 2 3 4 5 6 7 8; do q key ret; sleep 1.3; done
sleep 3
