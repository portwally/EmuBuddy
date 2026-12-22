/* The CoGS card: a network co-processor for the Apple II (cogs.c). */
#ifndef EMUBUDDY_COGS_H
#define EMUBUDDY_COGS_H

/* Puts the card into slot (1-7) or takes it out (0) */
void	cogs_attach(int slot);

extern int	g_cogs_slot;		/* config: its slot, 0 = none */
/* What the real card keeps in flash, as hex digits in the config; "" = none */
extern char	*g_cogs_prefs;		/* the settings of PREFS_SET */
extern char	*g_cogs_cardcfg;	/* the record of CARDCFG_SET */

#endif
