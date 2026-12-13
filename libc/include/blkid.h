#ifndef BLKID_H
#define BLKID_H

int blk_probe(const char *dev, char type[8], char label[64], char uuid[40]);

#endif
