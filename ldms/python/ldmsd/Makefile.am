pkgpythondir=${pythondir}/ldmsd
# configure picks util/py-compile if config/py-compile is too old for
# Python >= 3.12 (it imports the removed "imp" module).
py_compile = @LDMS_PY_COMPILE@
pkgpython_PYTHON = __init__.py ldmsd_setup.py ldmsd_util.py ldmsd_communicator.py ldmsd_config.py ldmsd_profiling.py parser_util.py hostlist.py
dist_bin_SCRIPTS = ldmsd_controller ldmsd_yaml_parser
