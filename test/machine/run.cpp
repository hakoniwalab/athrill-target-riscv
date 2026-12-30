/*
 * Copyright 2026 Hakoniwa Laboratory
 * SPDX-License-Identifier: MIT
 */
#include "machine_group.h"

#include <cstdio>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <string>

static bool create(MachineGroup &group, const char *memory, const char *config,
	const char *elf, const std::string &log, const std::string &diagnostics, unsigned index)
{
	const char *args[] = {"--machine", "-c1", "-m", memory, "-d", config,
		"-t6000000", "--console-log", log.c_str(), "--log", diagnostics.c_str(), elf};

	return group.parse(sizeof(args) / sizeof(args[0]), args, index) &&
		group.open_outputs(index) && group.create(index, nullptr, false) == 0;
}

static bool run_pair(char **args, bool fail_first, unsigned round)
{
	const auto suffix = std::to_string(round);
	const auto first_log = std::string(args[3]) + suffix;
	const auto second_log = std::string(args[7]) + suffix;
	const auto first_diagnostics = first_log + ".diag";
	const auto second_diagnostics = second_log + ".diag";
	MachineGroup first, second;
	if (!create(first, args[0], args[1], args[2], first_log, first_diagnostics, 0) ||
		!create(second, args[4], args[5], args[6], second_log, second_diagnostics, 1)) {
		return false;
	}
	if (second.machine->start_background().code != MachineError::Code::none) {
		return false;
	}
	std::thread survivor([&] { second.status = second.machine->run(); });
	const auto result = first.machine->start_background().code;
	if (result == MachineError::Code::none) {
		first.status = first.machine->run();
	}
	survivor.join();
	if (fail_first) {
		return result == MachineError::Code::configuration && second.status == 0;
	}
	std::ofstream clock_a(first_log + ".clock");
	std::ofstream clock_b(second_log + ".clock");
	clock_a << first.machine->clock.device_clock.clock;
	clock_b << second.machine->clock.device_clock.clock;
	return result == MachineError::Code::none && first.status == 0 && second.status == 0 && clock_a && clock_b;
}

int main(int argc, char **argv)
{
	if (argc != 11) {
		return 2;
	}
	const bool fail_first = std::strcmp(argv[1], "failure") == 0;
	const unsigned rounds = fail_first ? 1 : std::strtoul(argv[10], nullptr, 10);
	for (unsigned i = 0; i < rounds; ++i) {
		if (!run_pair(argv + 2, fail_first, i)) {
			std::fprintf(stderr, "Machine run failed in round %u\n", i + 1);
			return 1;
		}
	}
	return 0;
}
