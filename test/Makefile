# Tests of the hardware independent code, on the computer: make -C test
OUT ?= $(or $(XDG_CACHE_HOME),$(HOME)/.cache)/esp2ear/test
CORE = ../main/core
FLAGS = -std=c11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined --coverage -I$(CORE) -I../components/g722

run: $(OUT)/test_core
	rm -f $(OUT)/*.gcda
	$(OUT)/test_core
	cd $(OUT) && gcov -n test_core-*.gcda | grep -A1 "main/core" | grep -v '^--'

$(OUT)/test_core: test_core.c $(wildcard $(CORE)/*.c) $(wildcard $(CORE)/*.h) Makefile
	mkdir -p $(OUT)
	$(CC) $(FLAGS) -o $@ test_core.c $(wildcard $(CORE)/*.c) -lm

.PHONY: run
