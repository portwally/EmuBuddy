/* The PC Transporter's TransDrive floppy controller (an Apple ISM) and its
 * two PC drives: see transdrive.c. */
#ifndef TRANSDRIVE_H
#define TRANSDRIVE_H

#include <stdint.h>

void	transdrive_reset(uint64_t dfcyc);
unsigned transdrive_read(int reg, uint64_t dfcyc);
void	transdrive_write(int reg, unsigned val, uint64_t dfcyc);

/* drive 0 = TransDrive 1 (5.25", 360K), drive 1 = TransDrive 2 (3.5",
 * 720K). A PC disk image (.img/.ima, raw sectors). Returns 0 when it went
 * in. */
int	transdrive_insert(int drive, const char *path);
void	transdrive_eject(int drive);
const char *transdrive_path(int drive);	/* "" when empty */
int	transdrive_locked(int drive);	/* write protected */
int	transdrive_read_only(int drive);	/* the image file is read-only */
void	transdrive_set_lock(int drive, int on);
void	transdrive_flush(void);		/* write changed sectors back */

#endif
