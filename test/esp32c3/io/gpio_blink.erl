%% An output, and a button with an interrupt. SPDX-License-Identifier: MIT
-module(gpio_blink).
-export([start/0]).

%% GPIO 5 belongs to JTAG after a reset: gpio:init/1 takes it. GPIO 2 needs nothing.
-define(LED, 5).
-define(LED2, 2).
-define(BUTTON, 9).

start() ->
    ok = gpio:set_pin_mode(?LED, output),
    ok = gpio:set_pin_mode(?LED2, output),
    gpio:digital_write(?LED, high),
    gpio:digital_write(?LED, low),
    ok = gpio:init(?LED),
    ok = gpio:set_pin_mode(?LED, output),
    GPIO = gpio:open(),
    ok = gpio:set_direction(GPIO, ?BUTTON, input),
    ok = gpio:set_pin_pull(?BUTTON, up),
    erlang:display({button, gpio:digital_read(?BUTTON)}),
    ok = gpio:set_int(GPIO, ?BUTTON, both),
    blink(4),
    wait(2),
    erlang:display(done),
    receive nothing -> ok end.

blink(0) -> ok;
blink(N) ->
    gpio:digital_write(?LED, high),
    gpio:digital_write(?LED2, low),
    timer:sleep(50),
    gpio:digital_write(?LED, low),
    gpio:digital_write(?LED2, high),
    timer:sleep(50),
    blink(N - 1).

wait(0) -> ok;
wait(N) ->
    receive
        {gpio_interrupt, Pin} -> erlang:display({pressed, Pin, gpio:digital_read(Pin)})
    after 3000 -> erlang:display(no_interrupt)
    end,
    wait(N - 1).
