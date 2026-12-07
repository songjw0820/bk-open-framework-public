set(incs .)
set(srcs ap_main.c)

set(priv_req bk_board bk_modem_uart bk_net_diag driver lwip_intf_v2_1 bk_cli)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
