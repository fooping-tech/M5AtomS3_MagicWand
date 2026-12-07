/* Force-included before nnabla-c-runtime sources: Zephyr's CONFIG_LOG
 * (logging) collides with nnabla's CONFIG_LOG (Log function). -U cannot be
 * used because GCC applies -D/-U before -imacros autoconf.h. */
#undef CONFIG_LOG
