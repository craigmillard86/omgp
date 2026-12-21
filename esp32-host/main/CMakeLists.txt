# Each *_smoke.cpp is called once from app_main() (main.c); that call is what pulls its object
# out of libmain.a, and its references are what pull the component's members out of their own
# archive. core_smoke.cpp (spec 003 T045, #716) does this for omgp_core: before it, omgp_core was
# in REQUIRES only, so core/ was compiled under -fno-exceptions -fno-rtti but not linked (T003,
# #674). See tools/refimpl/test_esp32_link_smoke.py for why the distinction matters.
idf_component_register(SRCS "main.c" "l3_smoke.cpp" "link_smoke.cpp" "core_smoke.cpp" INCLUDE_DIRS "." REQUIRES omgp_l3 omgp_link omgp_core)
