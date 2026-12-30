%% Copyright 2026 Hakoniwa Laboratory
%% SPDX-License-Identifier: MIT
%% Joins the network ?SSID, gets an address, and sends data to port 7 of the router, which has to return it.
%% For AtomVM. An empty ?PSK is a network without a password.
-module(wifi).
-export([start/0]).

start() ->
    Self = self(),
    {ok, _} = network:start([{sta, [
        {ssid, list_to_binary(?SSID)}, {psk, list_to_binary(?PSK)},
        {connected, fun() -> erlang:display(joined) end},
        {disconnected, fun() -> erlang:display(not_joined) end},
        {got_ip, fun({Address, _, Router}) -> erlang:display({address, Address}), Self ! {router, Router} end}
    ]}]),
    Router = receive {router, R} -> R end,
    {ok, Udp} = gen_udp:open(0, [{active, false}, binary]),
    udp(Udp, Router, 20),
    erlang:display(udp_done),
    {ok, Tcp} = gen_tcp:connect(Router, 7, [{active, false}, binary]),
    tcp(Tcp, 10),
    erlang:display(tcp_done),
    gen_tcp:close(Tcp).

data(Seed, Size) ->
    list_to_binary([(Seed * 7 + I) band 255 || I <- lists:seq(1, Size)]).

udp(_, _, 0) ->
    ok;
udp(Socket, Router, N) ->
    Data = data(N, 60 * N),
    ok = gen_udp:send(Socket, Router, 7, Data),
    {ok, {Router, 7, Data}} = gen_udp:recv(Socket, 0, 5000),
    udp(Socket, Router, N - 1).

tcp(_, 0) ->
    ok;
tcp(Socket, N) ->
    Data = data(N, 1500),
    ok = gen_tcp:send(Socket, Data),
    returned(Socket, Data),
    tcp(Socket, N - 1).

returned(_, <<>>) ->
    ok;
returned(Socket, Data) ->
    {ok, Part} = gen_tcp:recv(Socket, 0, 5000),
    Size = byte_size(Part),
    <<Part:Size/binary, Rest/binary>> = Data,
    returned(Socket, Rest).
