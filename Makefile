.PHONY: all clean run test demo tunnel

all:
	cmake -B build
	cmake --build build

run: all
	./build/flight

# Same as `run` — the assignment spec asks for a `make demo` target.
demo: run

# Build + execute the unit tests. Returns nonzero on any failure.
test:
	cmake -B build
	cmake --build build --target flight_tests
	./build/flight_tests

clean:
	rm -rf build

blackbox: all
	./build/blackbox

# Headless wind tunnel for the aero model. Pass flags with ARGS, e.g. make tunnel ARGS="--speed 60 --csv"
tunnel:
	cmake -B build
	cmake --build build --target windtunnel
	./build/windtunnel $(ARGS)
