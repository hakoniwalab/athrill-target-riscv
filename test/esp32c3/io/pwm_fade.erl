%% LEDC on GPIO 5: 1 kHz, a duty of a quarter, then a fade. SPDX-License-Identifier: MIT
-module(pwm_fade).
-export([start/0]).

start() ->
    erlang:display({timer, ledc:timer_config([{duty_resolution, 10}, {freq_hz, 1000}, {speed_mode, 0}, {timer_num, 0}])}),
    erlang:display({channel, ledc:channel_config([{channel, 0}, {duty, 256}, {gpio_num, 5}, {speed_mode, 0}, {hpoint, 0}, {timer_sel, 0}])}),
    erlang:display({freq, ledc:get_freq(0, 0)}),
    timer:sleep(20),
    ok = ledc:fade_func_install(0),
    ok = ledc:set_fade_with_time(0, 0, 768, 100),
    ok = ledc:fade_start(0, 0, 0),
    timer:sleep(200),
    erlang:display({duty, ledc:get_duty(0, 0)}),
    erlang:display({stop, ledc:stop(0, 0, 1)}),
    erlang:display(done),
    receive nothing -> ok end.
