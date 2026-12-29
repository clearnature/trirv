#include <stdio.h>
int main(int argc,char**argv){int i;for(i=0;i<argc;i++)puts(argv[i]);return argc==2?0:3;}
