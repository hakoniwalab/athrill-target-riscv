%% A memory and an A/D converter on SPI2. SPDX-License-Identifier: MIT
-module(spi_talk).
-export([start/0]).

start() ->
    SPI = spi:open([{bus_config, [{miso, 2}, {mosi, 7}, {sclk, 6}]},
        {device_config, [
            {mem, [{clock_speed_hz, 10000000}, {mode, 0}, {cs, 10}, {address_len_bits, 0}]},
            {adc, [{clock_speed_hz, 1000000}, {mode, 0}, {cs, 3}, {address_len_bits, 0}]}]}]),
    {ok, Id} = spi:write_read(SPI, mem, #{write_data => <<16#9f, 0:32, 0:32, 0:8>>}),
    erlang:display({id, Id}),
    Data = << <<X>> || X <- lists:seq(1, 200) >>,
    ok = spi:write(SPI, mem, #{write_data => <<16#06>>}),
    ok = spi:write(SPI, mem, #{write_data => <<16#02, 16#10, 0, Data/binary>>}),
    {ok, All} = spi:write_read(SPI, mem, #{write_data => <<16#03, 16#10, 0, Data/binary>>}),
    erlang:display({same, All =:= <<0, 0, 0, Data/binary>>, byte_size(All)}),
    {ok, Three} = spi:write_read(SPI, adc, #{write_data => <<6, 16#40, 0>>}),
    <<_, High, Low>> = Three,
    Value = (High band 15) * 256 + Low,
    erlang:display({channel_1, Value}),
    erlang:display(done),
    receive nothing -> ok end.
