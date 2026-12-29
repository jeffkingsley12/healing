#ifndef HBME_CLI_INTERNAL_H
#define HBME_CLI_INTERNAL_H

#include <stdint.h>

int hbme_cli_main(int argc, char **argv);
int hbme_cli_cmd_info(int argc, char **argv);
int hbme_cli_cmd_fp(int argc, char **argv);
int hbme_cli_cmd_vib(int argc, char **argv);
int hbme_cli_cmd_exp(int argc, char **argv);
int hbme_cli_cmd_synth(int argc, char **argv);

int hbme_cli_parse_double(const char *s, double *out);
int hbme_cli_parse_u32(const char *s, uint32_t *out);

#endif /* HBME_CLI_INTERNAL_H */
