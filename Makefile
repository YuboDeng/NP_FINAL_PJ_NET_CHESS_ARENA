# Top-level builds do not start a listener or touch a developer's database.
.PHONY: all demo server gui database test test-db test-gui test-integration clean
all: server gui

PORT ?= 8080
PLAYERS ?= 2
demo: all
	python3 scripts/demo.py --port $(PORT) --players $(PLAYERS)

server:
	$(MAKE) -C server build
gui:
	$(MAKE) -C gui all
database:
	$(MAKE) -C database all
test-db:
	$(MAKE) -C database test
	python3 server/tests/test_rating.py
test-gui:
	$(MAKE) -C gui test
test-integration: server
	python3 tests/test_part3.py
test: test-db test-gui test-integration
	python3 tests/gui_live.py
clean:
	$(MAKE) -C server clean
	$(MAKE) -C gui clean
	$(MAKE) -C database clean
