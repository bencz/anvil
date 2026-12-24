/* A declarator with more pointer levels than any fixed bound (C11 5.2.4.1
 * asks for at least 12 and sets no limit): 40 levels in object
 * declarations, each level's qualifiers, a parameter, a type name in a cast
 * and in sizeof, all read back through every level. */
#include <stdio.h>

static int read_all(int **************************************** const deep)
{
    return ****************************************deep;
}

int main(void)
{
    int value = 7;
    int *level1 = &value;
    int ** level2 = &level1;
    int *** level3 = &level2;
    int **** level4 = &level3;
    int ***** const level5 = &level4;
    int ****** level6 = &level5;
    int ******* level7 = &level6;
    int ******** level8 = &level7;
    int ********* level9 = &level8;
    int ********** const level10 = &level9;
    int *********** level11 = &level10;
    int ************ level12 = &level11;
    int ************* level13 = &level12;
    int ************** level14 = &level13;
    int *************** const level15 = &level14;
    int **************** level16 = &level15;
    int ***************** level17 = &level16;
    int ****************** level18 = &level17;
    int ******************* level19 = &level18;
    int ******************** const level20 = &level19;
    int ********************* level21 = &level20;
    int ********************** level22 = &level21;
    int *********************** level23 = &level22;
    int ************************ level24 = &level23;
    int ************************* const level25 = &level24;
    int ************************** level26 = &level25;
    int *************************** level27 = &level26;
    int **************************** level28 = &level27;
    int ***************************** level29 = &level28;
    int ****************************** const level30 = &level29;
    int ******************************* level31 = &level30;
    int ******************************** level32 = &level31;
    int ********************************* level33 = &level32;
    int ********************************** level34 = &level33;
    int *********************************** const level35 = &level34;
    int ************************************ level36 = &level35;
    int ************************************* level37 = &level36;
    int ************************************** level38 = &level37;
    int *************************************** level39 = &level38;
    int **************************************** const level40 = &level39;
    void *erased = (void *)level40;
    int **************************************** back = (int ****************************************)erased;
    printf("%d %d %d\n", ****************************************back, read_all(level40), (int)(sizeof(int ************************************) == sizeof(void *)));
    return 0;
}
