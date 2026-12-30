%% Four voltages on GPIO 0 to 3. SPDX-License-Identifier: MIT
-module(adc_read).
-export([start/0]).

start() ->
    {ok, Unit} = esp_adc:init(),
    lists:foreach(fun({Pin, Att}) ->
        {ok, Ch} = esp_adc:acquire(Pin, Unit, bit_max, Att),
        erlang:display({Pin, Att, esp_adc:sample(Ch, Unit, [raw, voltage, {samples, 8}])})
    end, [{0, db_0}, {1, db_2_5}, {2, db_6}, {3, db_11}]),
    erlang:display(done),
    receive nothing -> ok end.
