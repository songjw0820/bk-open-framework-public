set(incs .)
set(srcs ap_main.c cli.c net_check.c ecm_lwip_v311.c)

set(priv_req bk_network_provisioning bk_modem_ecm bk_net_diag bk_usb lwip_intf_v2_1 bk_cli)

armino_component_register(SRCS "${srcs}" INCLUDE_DIRS "${incs}" PRIV_REQUIRES "${priv_req}")
