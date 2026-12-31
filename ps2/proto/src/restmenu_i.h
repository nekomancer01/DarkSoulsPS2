/* The frame restmenu.c gives the screens of shopmenu.c: a shop, what Frampt eats, Attune Magic */
#ifndef RESTMENU_I_H
#define RESTMENU_I_H

#include <tamtypes.h>

void rest_screen(const char *name);
void rest_done(void);                      /* it closes: back to the bonfire's list, or to who opened it */
void rest_note(const char *text);          /* a message with OK in its place, then it closes */
void rest_say(const char *text);           /* a message with OK over it */
/* A question over it, on CANCEL; max > 0: and how many, from 1 up to that. OK calls shop_answer(n), a new number shop_count(n) */
void rest_ask(const char *text, int max);
void rest_ask_text(const char *text);      /* its text from now on */
const char *rest_num(const char *colour, int v);
int rest_is(int node, const char *name);   /* the node is the element of that name */
/* a text every screen has: the help line and the key guide, then the character's values */
const char *rest_text(int node, const char *tag, const char *help, const char *keys);

/* shopmenu.c for restmenu.c */
int shop_open(int what);                   /* REST_SHOP, REST_FEED, REST_ATTUNE; 0: a message stands in its place */
void shop_input(u16 hit);
void shop_answer(int n);
void shop_count(int n);
void shop_want(void);                      /* the cards of what is about to show */
void shop_draw(void);
int shop_test_find(u32 id);                /* tests: the cursor onto that item; 0 not in the list */
int shop_test_row(void);
const char *shop_test_text(const char *name);

#endif
