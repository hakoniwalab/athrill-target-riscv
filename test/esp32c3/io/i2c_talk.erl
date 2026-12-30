%% A memory and a magnetometer on I2C. SPDX-License-Identifier: MIT
-module(i2c_talk).
-export([start/0]).

start() ->
    I2C = i2c:open([{scl, 5}, {sda, 6}, {clock_speed_hz, 400000}, {peripheral, "i2c0"}]),
    erlang:display({who_am_i, i2c:read_bytes(I2C, 16#0e, 0, 1)}),
    Page = <<"thirty-two bytes make one page.">>,
    erlang:display({write, i2c:write_bytes(I2C, 16#50, <<1, 0, Page/binary>>)}),
    timer:sleep(10),
    ok = i2c:write_bytes(I2C, 16#50, <<1, 0>>),
    {ok, Back} = i2c:read_bytes(I2C, 16#50, byte_size(Page)),
    erlang:display({same, Back =:= Page, Back}),
    erlang:display({nobody, i2c:write_bytes(I2C, 16#33, <<1>>)}),
    erlang:display(done),
    receive nothing -> ok end.
