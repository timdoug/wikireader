c33_ss = ss.source_set()
c33_ss.add(files(
  'cpu.c',
  'op_helper.c',
  'translate.c',
))

c33_user_ss = ss.source_set()
c33_user_ss.add(files('gdbstub.c'))

target_arch += {'c33': c33_ss}
target_user_arch += {'c33': c33_user_ss}
