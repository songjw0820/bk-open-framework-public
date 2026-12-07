set(incs .)
set(srcs ap_main.c)

set(priv_req bk_board bk_core_event bk_storage bk_net bk_wifi lwip_intf_v2_1 bk_cli)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
