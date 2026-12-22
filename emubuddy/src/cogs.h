/* The CoGS card: a network co-processor for the Apple II (cogs.c). */
#ifndef EMUBUDDY_COGS_H
#define EMUBUDDY_COGS_H

/* Puts the card into slot (1-7) or takes it out (0) */
void	cogs_attach(int slot);
int	cogs_here(int slot);		/* 1 = it is in this slot now */

/* Calls of its slot ROM (cogs_sp.c): entry is 0 for a start-up, 1 for the
 * ProDOS block call, 2 for the SmartPort call. The card's reset ends one that
 * is still waiting for the network. */
void	cogs_sp_call(int entry);
void	cogs_sp_reset(void);

extern int	g_cogs_slot;		/* config: its slot, 0 = none */
/* What the real card keeps in flash, as hex digits in the config; "" = none */
extern char	*g_cogs_prefs;		/* the settings of PREFS_SET */
extern char	*g_cogs_cardcfg;	/* the record of CARDCFG_SET */
extern char	*g_cogs_disk[8];	/* the image in each drive (cogs_vol.c) */

#endif
