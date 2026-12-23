/* Compile-time shape: a function of 1000 two-way branches in sequence, each
 * testing the value the one before it computed (a join's PHI compared with a
 * constant), the shape whose CFG cleanup walked the function once per join
 * on every round (doc/REVIEW.md R373). */
int diamonds(int x)
{
    if (x < 0)
        x = x + 0;
    else
        x = x * 3;
    if (x < 1)
        x = x + 1;
    else
        x = x * 3;
    if (x < 2)
        x = x + 2;
    else
        x = x * 3;
    if (x < 3)
        x = x + 3;
    else
        x = x * 3;
    if (x < 4)
        x = x + 4;
    else
        x = x * 3;
    if (x < 5)
        x = x + 5;
    else
        x = x * 3;
    if (x < 6)
        x = x + 6;
    else
        x = x * 3;
    if (x < 7)
        x = x + 7;
    else
        x = x * 3;
    if (x < 8)
        x = x + 8;
    else
        x = x * 3;
    if (x < 9)
        x = x + 9;
    else
        x = x * 3;
    if (x < 10)
        x = x + 10;
    else
        x = x * 3;
    if (x < 11)
        x = x + 11;
    else
        x = x * 3;
    if (x < 12)
        x = x + 12;
    else
        x = x * 3;
    if (x < 13)
        x = x + 13;
    else
        x = x * 3;
    if (x < 14)
        x = x + 14;
    else
        x = x * 3;
    if (x < 15)
        x = x + 15;
    else
        x = x * 3;
    if (x < 16)
        x = x + 16;
    else
        x = x * 3;
    if (x < 17)
        x = x + 17;
    else
        x = x * 3;
    if (x < 18)
        x = x + 18;
    else
        x = x * 3;
    if (x < 19)
        x = x + 19;
    else
        x = x * 3;
    if (x < 20)
        x = x + 20;
    else
        x = x * 3;
    if (x < 21)
        x = x + 21;
    else
        x = x * 3;
    if (x < 22)
        x = x + 22;
    else
        x = x * 3;
    if (x < 23)
        x = x + 23;
    else
        x = x * 3;
    if (x < 24)
        x = x + 24;
    else
        x = x * 3;
    if (x < 25)
        x = x + 25;
    else
        x = x * 3;
    if (x < 26)
        x = x + 26;
    else
        x = x * 3;
    if (x < 27)
        x = x + 27;
    else
        x = x * 3;
    if (x < 28)
        x = x + 28;
    else
        x = x * 3;
    if (x < 29)
        x = x + 29;
    else
        x = x * 3;
    if (x < 30)
        x = x + 30;
    else
        x = x * 3;
    if (x < 31)
        x = x + 31;
    else
        x = x * 3;
    if (x < 32)
        x = x + 32;
    else
        x = x * 3;
    if (x < 33)
        x = x + 33;
    else
        x = x * 3;
    if (x < 34)
        x = x + 34;
    else
        x = x * 3;
    if (x < 35)
        x = x + 35;
    else
        x = x * 3;
    if (x < 36)
        x = x + 36;
    else
        x = x * 3;
    if (x < 37)
        x = x + 37;
    else
        x = x * 3;
    if (x < 38)
        x = x + 38;
    else
        x = x * 3;
    if (x < 39)
        x = x + 39;
    else
        x = x * 3;
    if (x < 40)
        x = x + 40;
    else
        x = x * 3;
    if (x < 41)
        x = x + 41;
    else
        x = x * 3;
    if (x < 42)
        x = x + 42;
    else
        x = x * 3;
    if (x < 43)
        x = x + 43;
    else
        x = x * 3;
    if (x < 44)
        x = x + 44;
    else
        x = x * 3;
    if (x < 45)
        x = x + 45;
    else
        x = x * 3;
    if (x < 46)
        x = x + 46;
    else
        x = x * 3;
    if (x < 47)
        x = x + 47;
    else
        x = x * 3;
    if (x < 48)
        x = x + 48;
    else
        x = x * 3;
    if (x < 49)
        x = x + 49;
    else
        x = x * 3;
    if (x < 50)
        x = x + 50;
    else
        x = x * 3;
    if (x < 51)
        x = x + 51;
    else
        x = x * 3;
    if (x < 52)
        x = x + 52;
    else
        x = x * 3;
    if (x < 53)
        x = x + 53;
    else
        x = x * 3;
    if (x < 54)
        x = x + 54;
    else
        x = x * 3;
    if (x < 55)
        x = x + 55;
    else
        x = x * 3;
    if (x < 56)
        x = x + 56;
    else
        x = x * 3;
    if (x < 57)
        x = x + 57;
    else
        x = x * 3;
    if (x < 58)
        x = x + 58;
    else
        x = x * 3;
    if (x < 59)
        x = x + 59;
    else
        x = x * 3;
    if (x < 60)
        x = x + 60;
    else
        x = x * 3;
    if (x < 61)
        x = x + 61;
    else
        x = x * 3;
    if (x < 62)
        x = x + 62;
    else
        x = x * 3;
    if (x < 63)
        x = x + 63;
    else
        x = x * 3;
    if (x < 64)
        x = x + 64;
    else
        x = x * 3;
    if (x < 65)
        x = x + 65;
    else
        x = x * 3;
    if (x < 66)
        x = x + 66;
    else
        x = x * 3;
    if (x < 67)
        x = x + 67;
    else
        x = x * 3;
    if (x < 68)
        x = x + 68;
    else
        x = x * 3;
    if (x < 69)
        x = x + 69;
    else
        x = x * 3;
    if (x < 70)
        x = x + 70;
    else
        x = x * 3;
    if (x < 71)
        x = x + 71;
    else
        x = x * 3;
    if (x < 72)
        x = x + 72;
    else
        x = x * 3;
    if (x < 73)
        x = x + 73;
    else
        x = x * 3;
    if (x < 74)
        x = x + 74;
    else
        x = x * 3;
    if (x < 75)
        x = x + 75;
    else
        x = x * 3;
    if (x < 76)
        x = x + 76;
    else
        x = x * 3;
    if (x < 77)
        x = x + 77;
    else
        x = x * 3;
    if (x < 78)
        x = x + 78;
    else
        x = x * 3;
    if (x < 79)
        x = x + 79;
    else
        x = x * 3;
    if (x < 80)
        x = x + 80;
    else
        x = x * 3;
    if (x < 81)
        x = x + 81;
    else
        x = x * 3;
    if (x < 82)
        x = x + 82;
    else
        x = x * 3;
    if (x < 83)
        x = x + 83;
    else
        x = x * 3;
    if (x < 84)
        x = x + 84;
    else
        x = x * 3;
    if (x < 85)
        x = x + 85;
    else
        x = x * 3;
    if (x < 86)
        x = x + 86;
    else
        x = x * 3;
    if (x < 87)
        x = x + 87;
    else
        x = x * 3;
    if (x < 88)
        x = x + 88;
    else
        x = x * 3;
    if (x < 89)
        x = x + 89;
    else
        x = x * 3;
    if (x < 90)
        x = x + 90;
    else
        x = x * 3;
    if (x < 91)
        x = x + 91;
    else
        x = x * 3;
    if (x < 92)
        x = x + 92;
    else
        x = x * 3;
    if (x < 93)
        x = x + 93;
    else
        x = x * 3;
    if (x < 94)
        x = x + 94;
    else
        x = x * 3;
    if (x < 95)
        x = x + 95;
    else
        x = x * 3;
    if (x < 96)
        x = x + 96;
    else
        x = x * 3;
    if (x < 97)
        x = x + 97;
    else
        x = x * 3;
    if (x < 98)
        x = x + 98;
    else
        x = x * 3;
    if (x < 99)
        x = x + 99;
    else
        x = x * 3;
    if (x < 100)
        x = x + 100;
    else
        x = x * 3;
    if (x < 101)
        x = x + 101;
    else
        x = x * 3;
    if (x < 102)
        x = x + 102;
    else
        x = x * 3;
    if (x < 103)
        x = x + 103;
    else
        x = x * 3;
    if (x < 104)
        x = x + 104;
    else
        x = x * 3;
    if (x < 105)
        x = x + 105;
    else
        x = x * 3;
    if (x < 106)
        x = x + 106;
    else
        x = x * 3;
    if (x < 107)
        x = x + 107;
    else
        x = x * 3;
    if (x < 108)
        x = x + 108;
    else
        x = x * 3;
    if (x < 109)
        x = x + 109;
    else
        x = x * 3;
    if (x < 110)
        x = x + 110;
    else
        x = x * 3;
    if (x < 111)
        x = x + 111;
    else
        x = x * 3;
    if (x < 112)
        x = x + 112;
    else
        x = x * 3;
    if (x < 113)
        x = x + 113;
    else
        x = x * 3;
    if (x < 114)
        x = x + 114;
    else
        x = x * 3;
    if (x < 115)
        x = x + 115;
    else
        x = x * 3;
    if (x < 116)
        x = x + 116;
    else
        x = x * 3;
    if (x < 117)
        x = x + 117;
    else
        x = x * 3;
    if (x < 118)
        x = x + 118;
    else
        x = x * 3;
    if (x < 119)
        x = x + 119;
    else
        x = x * 3;
    if (x < 120)
        x = x + 120;
    else
        x = x * 3;
    if (x < 121)
        x = x + 121;
    else
        x = x * 3;
    if (x < 122)
        x = x + 122;
    else
        x = x * 3;
    if (x < 123)
        x = x + 123;
    else
        x = x * 3;
    if (x < 124)
        x = x + 124;
    else
        x = x * 3;
    if (x < 125)
        x = x + 125;
    else
        x = x * 3;
    if (x < 126)
        x = x + 126;
    else
        x = x * 3;
    if (x < 127)
        x = x + 127;
    else
        x = x * 3;
    if (x < 128)
        x = x + 128;
    else
        x = x * 3;
    if (x < 129)
        x = x + 129;
    else
        x = x * 3;
    if (x < 130)
        x = x + 130;
    else
        x = x * 3;
    if (x < 131)
        x = x + 131;
    else
        x = x * 3;
    if (x < 132)
        x = x + 132;
    else
        x = x * 3;
    if (x < 133)
        x = x + 133;
    else
        x = x * 3;
    if (x < 134)
        x = x + 134;
    else
        x = x * 3;
    if (x < 135)
        x = x + 135;
    else
        x = x * 3;
    if (x < 136)
        x = x + 136;
    else
        x = x * 3;
    if (x < 137)
        x = x + 137;
    else
        x = x * 3;
    if (x < 138)
        x = x + 138;
    else
        x = x * 3;
    if (x < 139)
        x = x + 139;
    else
        x = x * 3;
    if (x < 140)
        x = x + 140;
    else
        x = x * 3;
    if (x < 141)
        x = x + 141;
    else
        x = x * 3;
    if (x < 142)
        x = x + 142;
    else
        x = x * 3;
    if (x < 143)
        x = x + 143;
    else
        x = x * 3;
    if (x < 144)
        x = x + 144;
    else
        x = x * 3;
    if (x < 145)
        x = x + 145;
    else
        x = x * 3;
    if (x < 146)
        x = x + 146;
    else
        x = x * 3;
    if (x < 147)
        x = x + 147;
    else
        x = x * 3;
    if (x < 148)
        x = x + 148;
    else
        x = x * 3;
    if (x < 149)
        x = x + 149;
    else
        x = x * 3;
    if (x < 150)
        x = x + 150;
    else
        x = x * 3;
    if (x < 151)
        x = x + 151;
    else
        x = x * 3;
    if (x < 152)
        x = x + 152;
    else
        x = x * 3;
    if (x < 153)
        x = x + 153;
    else
        x = x * 3;
    if (x < 154)
        x = x + 154;
    else
        x = x * 3;
    if (x < 155)
        x = x + 155;
    else
        x = x * 3;
    if (x < 156)
        x = x + 156;
    else
        x = x * 3;
    if (x < 157)
        x = x + 157;
    else
        x = x * 3;
    if (x < 158)
        x = x + 158;
    else
        x = x * 3;
    if (x < 159)
        x = x + 159;
    else
        x = x * 3;
    if (x < 160)
        x = x + 160;
    else
        x = x * 3;
    if (x < 161)
        x = x + 161;
    else
        x = x * 3;
    if (x < 162)
        x = x + 162;
    else
        x = x * 3;
    if (x < 163)
        x = x + 163;
    else
        x = x * 3;
    if (x < 164)
        x = x + 164;
    else
        x = x * 3;
    if (x < 165)
        x = x + 165;
    else
        x = x * 3;
    if (x < 166)
        x = x + 166;
    else
        x = x * 3;
    if (x < 167)
        x = x + 167;
    else
        x = x * 3;
    if (x < 168)
        x = x + 168;
    else
        x = x * 3;
    if (x < 169)
        x = x + 169;
    else
        x = x * 3;
    if (x < 170)
        x = x + 170;
    else
        x = x * 3;
    if (x < 171)
        x = x + 171;
    else
        x = x * 3;
    if (x < 172)
        x = x + 172;
    else
        x = x * 3;
    if (x < 173)
        x = x + 173;
    else
        x = x * 3;
    if (x < 174)
        x = x + 174;
    else
        x = x * 3;
    if (x < 175)
        x = x + 175;
    else
        x = x * 3;
    if (x < 176)
        x = x + 176;
    else
        x = x * 3;
    if (x < 177)
        x = x + 177;
    else
        x = x * 3;
    if (x < 178)
        x = x + 178;
    else
        x = x * 3;
    if (x < 179)
        x = x + 179;
    else
        x = x * 3;
    if (x < 180)
        x = x + 180;
    else
        x = x * 3;
    if (x < 181)
        x = x + 181;
    else
        x = x * 3;
    if (x < 182)
        x = x + 182;
    else
        x = x * 3;
    if (x < 183)
        x = x + 183;
    else
        x = x * 3;
    if (x < 184)
        x = x + 184;
    else
        x = x * 3;
    if (x < 185)
        x = x + 185;
    else
        x = x * 3;
    if (x < 186)
        x = x + 186;
    else
        x = x * 3;
    if (x < 187)
        x = x + 187;
    else
        x = x * 3;
    if (x < 188)
        x = x + 188;
    else
        x = x * 3;
    if (x < 189)
        x = x + 189;
    else
        x = x * 3;
    if (x < 190)
        x = x + 190;
    else
        x = x * 3;
    if (x < 191)
        x = x + 191;
    else
        x = x * 3;
    if (x < 192)
        x = x + 192;
    else
        x = x * 3;
    if (x < 193)
        x = x + 193;
    else
        x = x * 3;
    if (x < 194)
        x = x + 194;
    else
        x = x * 3;
    if (x < 195)
        x = x + 195;
    else
        x = x * 3;
    if (x < 196)
        x = x + 196;
    else
        x = x * 3;
    if (x < 197)
        x = x + 197;
    else
        x = x * 3;
    if (x < 198)
        x = x + 198;
    else
        x = x * 3;
    if (x < 199)
        x = x + 199;
    else
        x = x * 3;
    if (x < 200)
        x = x + 200;
    else
        x = x * 3;
    if (x < 201)
        x = x + 201;
    else
        x = x * 3;
    if (x < 202)
        x = x + 202;
    else
        x = x * 3;
    if (x < 203)
        x = x + 203;
    else
        x = x * 3;
    if (x < 204)
        x = x + 204;
    else
        x = x * 3;
    if (x < 205)
        x = x + 205;
    else
        x = x * 3;
    if (x < 206)
        x = x + 206;
    else
        x = x * 3;
    if (x < 207)
        x = x + 207;
    else
        x = x * 3;
    if (x < 208)
        x = x + 208;
    else
        x = x * 3;
    if (x < 209)
        x = x + 209;
    else
        x = x * 3;
    if (x < 210)
        x = x + 210;
    else
        x = x * 3;
    if (x < 211)
        x = x + 211;
    else
        x = x * 3;
    if (x < 212)
        x = x + 212;
    else
        x = x * 3;
    if (x < 213)
        x = x + 213;
    else
        x = x * 3;
    if (x < 214)
        x = x + 214;
    else
        x = x * 3;
    if (x < 215)
        x = x + 215;
    else
        x = x * 3;
    if (x < 216)
        x = x + 216;
    else
        x = x * 3;
    if (x < 217)
        x = x + 217;
    else
        x = x * 3;
    if (x < 218)
        x = x + 218;
    else
        x = x * 3;
    if (x < 219)
        x = x + 219;
    else
        x = x * 3;
    if (x < 220)
        x = x + 220;
    else
        x = x * 3;
    if (x < 221)
        x = x + 221;
    else
        x = x * 3;
    if (x < 222)
        x = x + 222;
    else
        x = x * 3;
    if (x < 223)
        x = x + 223;
    else
        x = x * 3;
    if (x < 224)
        x = x + 224;
    else
        x = x * 3;
    if (x < 225)
        x = x + 225;
    else
        x = x * 3;
    if (x < 226)
        x = x + 226;
    else
        x = x * 3;
    if (x < 227)
        x = x + 227;
    else
        x = x * 3;
    if (x < 228)
        x = x + 228;
    else
        x = x * 3;
    if (x < 229)
        x = x + 229;
    else
        x = x * 3;
    if (x < 230)
        x = x + 230;
    else
        x = x * 3;
    if (x < 231)
        x = x + 231;
    else
        x = x * 3;
    if (x < 232)
        x = x + 232;
    else
        x = x * 3;
    if (x < 233)
        x = x + 233;
    else
        x = x * 3;
    if (x < 234)
        x = x + 234;
    else
        x = x * 3;
    if (x < 235)
        x = x + 235;
    else
        x = x * 3;
    if (x < 236)
        x = x + 236;
    else
        x = x * 3;
    if (x < 237)
        x = x + 237;
    else
        x = x * 3;
    if (x < 238)
        x = x + 238;
    else
        x = x * 3;
    if (x < 239)
        x = x + 239;
    else
        x = x * 3;
    if (x < 240)
        x = x + 240;
    else
        x = x * 3;
    if (x < 241)
        x = x + 241;
    else
        x = x * 3;
    if (x < 242)
        x = x + 242;
    else
        x = x * 3;
    if (x < 243)
        x = x + 243;
    else
        x = x * 3;
    if (x < 244)
        x = x + 244;
    else
        x = x * 3;
    if (x < 245)
        x = x + 245;
    else
        x = x * 3;
    if (x < 246)
        x = x + 246;
    else
        x = x * 3;
    if (x < 247)
        x = x + 247;
    else
        x = x * 3;
    if (x < 248)
        x = x + 248;
    else
        x = x * 3;
    if (x < 249)
        x = x + 249;
    else
        x = x * 3;
    if (x < 250)
        x = x + 250;
    else
        x = x * 3;
    if (x < 251)
        x = x + 251;
    else
        x = x * 3;
    if (x < 252)
        x = x + 252;
    else
        x = x * 3;
    if (x < 253)
        x = x + 253;
    else
        x = x * 3;
    if (x < 254)
        x = x + 254;
    else
        x = x * 3;
    if (x < 255)
        x = x + 255;
    else
        x = x * 3;
    if (x < 256)
        x = x + 256;
    else
        x = x * 3;
    if (x < 257)
        x = x + 257;
    else
        x = x * 3;
    if (x < 258)
        x = x + 258;
    else
        x = x * 3;
    if (x < 259)
        x = x + 259;
    else
        x = x * 3;
    if (x < 260)
        x = x + 260;
    else
        x = x * 3;
    if (x < 261)
        x = x + 261;
    else
        x = x * 3;
    if (x < 262)
        x = x + 262;
    else
        x = x * 3;
    if (x < 263)
        x = x + 263;
    else
        x = x * 3;
    if (x < 264)
        x = x + 264;
    else
        x = x * 3;
    if (x < 265)
        x = x + 265;
    else
        x = x * 3;
    if (x < 266)
        x = x + 266;
    else
        x = x * 3;
    if (x < 267)
        x = x + 267;
    else
        x = x * 3;
    if (x < 268)
        x = x + 268;
    else
        x = x * 3;
    if (x < 269)
        x = x + 269;
    else
        x = x * 3;
    if (x < 270)
        x = x + 270;
    else
        x = x * 3;
    if (x < 271)
        x = x + 271;
    else
        x = x * 3;
    if (x < 272)
        x = x + 272;
    else
        x = x * 3;
    if (x < 273)
        x = x + 273;
    else
        x = x * 3;
    if (x < 274)
        x = x + 274;
    else
        x = x * 3;
    if (x < 275)
        x = x + 275;
    else
        x = x * 3;
    if (x < 276)
        x = x + 276;
    else
        x = x * 3;
    if (x < 277)
        x = x + 277;
    else
        x = x * 3;
    if (x < 278)
        x = x + 278;
    else
        x = x * 3;
    if (x < 279)
        x = x + 279;
    else
        x = x * 3;
    if (x < 280)
        x = x + 280;
    else
        x = x * 3;
    if (x < 281)
        x = x + 281;
    else
        x = x * 3;
    if (x < 282)
        x = x + 282;
    else
        x = x * 3;
    if (x < 283)
        x = x + 283;
    else
        x = x * 3;
    if (x < 284)
        x = x + 284;
    else
        x = x * 3;
    if (x < 285)
        x = x + 285;
    else
        x = x * 3;
    if (x < 286)
        x = x + 286;
    else
        x = x * 3;
    if (x < 287)
        x = x + 287;
    else
        x = x * 3;
    if (x < 288)
        x = x + 288;
    else
        x = x * 3;
    if (x < 289)
        x = x + 289;
    else
        x = x * 3;
    if (x < 290)
        x = x + 290;
    else
        x = x * 3;
    if (x < 291)
        x = x + 291;
    else
        x = x * 3;
    if (x < 292)
        x = x + 292;
    else
        x = x * 3;
    if (x < 293)
        x = x + 293;
    else
        x = x * 3;
    if (x < 294)
        x = x + 294;
    else
        x = x * 3;
    if (x < 295)
        x = x + 295;
    else
        x = x * 3;
    if (x < 296)
        x = x + 296;
    else
        x = x * 3;
    if (x < 297)
        x = x + 297;
    else
        x = x * 3;
    if (x < 298)
        x = x + 298;
    else
        x = x * 3;
    if (x < 299)
        x = x + 299;
    else
        x = x * 3;
    if (x < 300)
        x = x + 300;
    else
        x = x * 3;
    if (x < 301)
        x = x + 301;
    else
        x = x * 3;
    if (x < 302)
        x = x + 302;
    else
        x = x * 3;
    if (x < 303)
        x = x + 303;
    else
        x = x * 3;
    if (x < 304)
        x = x + 304;
    else
        x = x * 3;
    if (x < 305)
        x = x + 305;
    else
        x = x * 3;
    if (x < 306)
        x = x + 306;
    else
        x = x * 3;
    if (x < 307)
        x = x + 307;
    else
        x = x * 3;
    if (x < 308)
        x = x + 308;
    else
        x = x * 3;
    if (x < 309)
        x = x + 309;
    else
        x = x * 3;
    if (x < 310)
        x = x + 310;
    else
        x = x * 3;
    if (x < 311)
        x = x + 311;
    else
        x = x * 3;
    if (x < 312)
        x = x + 312;
    else
        x = x * 3;
    if (x < 313)
        x = x + 313;
    else
        x = x * 3;
    if (x < 314)
        x = x + 314;
    else
        x = x * 3;
    if (x < 315)
        x = x + 315;
    else
        x = x * 3;
    if (x < 316)
        x = x + 316;
    else
        x = x * 3;
    if (x < 317)
        x = x + 317;
    else
        x = x * 3;
    if (x < 318)
        x = x + 318;
    else
        x = x * 3;
    if (x < 319)
        x = x + 319;
    else
        x = x * 3;
    if (x < 320)
        x = x + 320;
    else
        x = x * 3;
    if (x < 321)
        x = x + 321;
    else
        x = x * 3;
    if (x < 322)
        x = x + 322;
    else
        x = x * 3;
    if (x < 323)
        x = x + 323;
    else
        x = x * 3;
    if (x < 324)
        x = x + 324;
    else
        x = x * 3;
    if (x < 325)
        x = x + 325;
    else
        x = x * 3;
    if (x < 326)
        x = x + 326;
    else
        x = x * 3;
    if (x < 327)
        x = x + 327;
    else
        x = x * 3;
    if (x < 328)
        x = x + 328;
    else
        x = x * 3;
    if (x < 329)
        x = x + 329;
    else
        x = x * 3;
    if (x < 330)
        x = x + 330;
    else
        x = x * 3;
    if (x < 331)
        x = x + 331;
    else
        x = x * 3;
    if (x < 332)
        x = x + 332;
    else
        x = x * 3;
    if (x < 333)
        x = x + 333;
    else
        x = x * 3;
    if (x < 334)
        x = x + 334;
    else
        x = x * 3;
    if (x < 335)
        x = x + 335;
    else
        x = x * 3;
    if (x < 336)
        x = x + 336;
    else
        x = x * 3;
    if (x < 337)
        x = x + 337;
    else
        x = x * 3;
    if (x < 338)
        x = x + 338;
    else
        x = x * 3;
    if (x < 339)
        x = x + 339;
    else
        x = x * 3;
    if (x < 340)
        x = x + 340;
    else
        x = x * 3;
    if (x < 341)
        x = x + 341;
    else
        x = x * 3;
    if (x < 342)
        x = x + 342;
    else
        x = x * 3;
    if (x < 343)
        x = x + 343;
    else
        x = x * 3;
    if (x < 344)
        x = x + 344;
    else
        x = x * 3;
    if (x < 345)
        x = x + 345;
    else
        x = x * 3;
    if (x < 346)
        x = x + 346;
    else
        x = x * 3;
    if (x < 347)
        x = x + 347;
    else
        x = x * 3;
    if (x < 348)
        x = x + 348;
    else
        x = x * 3;
    if (x < 349)
        x = x + 349;
    else
        x = x * 3;
    if (x < 350)
        x = x + 350;
    else
        x = x * 3;
    if (x < 351)
        x = x + 351;
    else
        x = x * 3;
    if (x < 352)
        x = x + 352;
    else
        x = x * 3;
    if (x < 353)
        x = x + 353;
    else
        x = x * 3;
    if (x < 354)
        x = x + 354;
    else
        x = x * 3;
    if (x < 355)
        x = x + 355;
    else
        x = x * 3;
    if (x < 356)
        x = x + 356;
    else
        x = x * 3;
    if (x < 357)
        x = x + 357;
    else
        x = x * 3;
    if (x < 358)
        x = x + 358;
    else
        x = x * 3;
    if (x < 359)
        x = x + 359;
    else
        x = x * 3;
    if (x < 360)
        x = x + 360;
    else
        x = x * 3;
    if (x < 361)
        x = x + 361;
    else
        x = x * 3;
    if (x < 362)
        x = x + 362;
    else
        x = x * 3;
    if (x < 363)
        x = x + 363;
    else
        x = x * 3;
    if (x < 364)
        x = x + 364;
    else
        x = x * 3;
    if (x < 365)
        x = x + 365;
    else
        x = x * 3;
    if (x < 366)
        x = x + 366;
    else
        x = x * 3;
    if (x < 367)
        x = x + 367;
    else
        x = x * 3;
    if (x < 368)
        x = x + 368;
    else
        x = x * 3;
    if (x < 369)
        x = x + 369;
    else
        x = x * 3;
    if (x < 370)
        x = x + 370;
    else
        x = x * 3;
    if (x < 371)
        x = x + 371;
    else
        x = x * 3;
    if (x < 372)
        x = x + 372;
    else
        x = x * 3;
    if (x < 373)
        x = x + 373;
    else
        x = x * 3;
    if (x < 374)
        x = x + 374;
    else
        x = x * 3;
    if (x < 375)
        x = x + 375;
    else
        x = x * 3;
    if (x < 376)
        x = x + 376;
    else
        x = x * 3;
    if (x < 377)
        x = x + 377;
    else
        x = x * 3;
    if (x < 378)
        x = x + 378;
    else
        x = x * 3;
    if (x < 379)
        x = x + 379;
    else
        x = x * 3;
    if (x < 380)
        x = x + 380;
    else
        x = x * 3;
    if (x < 381)
        x = x + 381;
    else
        x = x * 3;
    if (x < 382)
        x = x + 382;
    else
        x = x * 3;
    if (x < 383)
        x = x + 383;
    else
        x = x * 3;
    if (x < 384)
        x = x + 384;
    else
        x = x * 3;
    if (x < 385)
        x = x + 385;
    else
        x = x * 3;
    if (x < 386)
        x = x + 386;
    else
        x = x * 3;
    if (x < 387)
        x = x + 387;
    else
        x = x * 3;
    if (x < 388)
        x = x + 388;
    else
        x = x * 3;
    if (x < 389)
        x = x + 389;
    else
        x = x * 3;
    if (x < 390)
        x = x + 390;
    else
        x = x * 3;
    if (x < 391)
        x = x + 391;
    else
        x = x * 3;
    if (x < 392)
        x = x + 392;
    else
        x = x * 3;
    if (x < 393)
        x = x + 393;
    else
        x = x * 3;
    if (x < 394)
        x = x + 394;
    else
        x = x * 3;
    if (x < 395)
        x = x + 395;
    else
        x = x * 3;
    if (x < 396)
        x = x + 396;
    else
        x = x * 3;
    if (x < 397)
        x = x + 397;
    else
        x = x * 3;
    if (x < 398)
        x = x + 398;
    else
        x = x * 3;
    if (x < 399)
        x = x + 399;
    else
        x = x * 3;
    if (x < 400)
        x = x + 400;
    else
        x = x * 3;
    if (x < 401)
        x = x + 401;
    else
        x = x * 3;
    if (x < 402)
        x = x + 402;
    else
        x = x * 3;
    if (x < 403)
        x = x + 403;
    else
        x = x * 3;
    if (x < 404)
        x = x + 404;
    else
        x = x * 3;
    if (x < 405)
        x = x + 405;
    else
        x = x * 3;
    if (x < 406)
        x = x + 406;
    else
        x = x * 3;
    if (x < 407)
        x = x + 407;
    else
        x = x * 3;
    if (x < 408)
        x = x + 408;
    else
        x = x * 3;
    if (x < 409)
        x = x + 409;
    else
        x = x * 3;
    if (x < 410)
        x = x + 410;
    else
        x = x * 3;
    if (x < 411)
        x = x + 411;
    else
        x = x * 3;
    if (x < 412)
        x = x + 412;
    else
        x = x * 3;
    if (x < 413)
        x = x + 413;
    else
        x = x * 3;
    if (x < 414)
        x = x + 414;
    else
        x = x * 3;
    if (x < 415)
        x = x + 415;
    else
        x = x * 3;
    if (x < 416)
        x = x + 416;
    else
        x = x * 3;
    if (x < 417)
        x = x + 417;
    else
        x = x * 3;
    if (x < 418)
        x = x + 418;
    else
        x = x * 3;
    if (x < 419)
        x = x + 419;
    else
        x = x * 3;
    if (x < 420)
        x = x + 420;
    else
        x = x * 3;
    if (x < 421)
        x = x + 421;
    else
        x = x * 3;
    if (x < 422)
        x = x + 422;
    else
        x = x * 3;
    if (x < 423)
        x = x + 423;
    else
        x = x * 3;
    if (x < 424)
        x = x + 424;
    else
        x = x * 3;
    if (x < 425)
        x = x + 425;
    else
        x = x * 3;
    if (x < 426)
        x = x + 426;
    else
        x = x * 3;
    if (x < 427)
        x = x + 427;
    else
        x = x * 3;
    if (x < 428)
        x = x + 428;
    else
        x = x * 3;
    if (x < 429)
        x = x + 429;
    else
        x = x * 3;
    if (x < 430)
        x = x + 430;
    else
        x = x * 3;
    if (x < 431)
        x = x + 431;
    else
        x = x * 3;
    if (x < 432)
        x = x + 432;
    else
        x = x * 3;
    if (x < 433)
        x = x + 433;
    else
        x = x * 3;
    if (x < 434)
        x = x + 434;
    else
        x = x * 3;
    if (x < 435)
        x = x + 435;
    else
        x = x * 3;
    if (x < 436)
        x = x + 436;
    else
        x = x * 3;
    if (x < 437)
        x = x + 437;
    else
        x = x * 3;
    if (x < 438)
        x = x + 438;
    else
        x = x * 3;
    if (x < 439)
        x = x + 439;
    else
        x = x * 3;
    if (x < 440)
        x = x + 440;
    else
        x = x * 3;
    if (x < 441)
        x = x + 441;
    else
        x = x * 3;
    if (x < 442)
        x = x + 442;
    else
        x = x * 3;
    if (x < 443)
        x = x + 443;
    else
        x = x * 3;
    if (x < 444)
        x = x + 444;
    else
        x = x * 3;
    if (x < 445)
        x = x + 445;
    else
        x = x * 3;
    if (x < 446)
        x = x + 446;
    else
        x = x * 3;
    if (x < 447)
        x = x + 447;
    else
        x = x * 3;
    if (x < 448)
        x = x + 448;
    else
        x = x * 3;
    if (x < 449)
        x = x + 449;
    else
        x = x * 3;
    if (x < 450)
        x = x + 450;
    else
        x = x * 3;
    if (x < 451)
        x = x + 451;
    else
        x = x * 3;
    if (x < 452)
        x = x + 452;
    else
        x = x * 3;
    if (x < 453)
        x = x + 453;
    else
        x = x * 3;
    if (x < 454)
        x = x + 454;
    else
        x = x * 3;
    if (x < 455)
        x = x + 455;
    else
        x = x * 3;
    if (x < 456)
        x = x + 456;
    else
        x = x * 3;
    if (x < 457)
        x = x + 457;
    else
        x = x * 3;
    if (x < 458)
        x = x + 458;
    else
        x = x * 3;
    if (x < 459)
        x = x + 459;
    else
        x = x * 3;
    if (x < 460)
        x = x + 460;
    else
        x = x * 3;
    if (x < 461)
        x = x + 461;
    else
        x = x * 3;
    if (x < 462)
        x = x + 462;
    else
        x = x * 3;
    if (x < 463)
        x = x + 463;
    else
        x = x * 3;
    if (x < 464)
        x = x + 464;
    else
        x = x * 3;
    if (x < 465)
        x = x + 465;
    else
        x = x * 3;
    if (x < 466)
        x = x + 466;
    else
        x = x * 3;
    if (x < 467)
        x = x + 467;
    else
        x = x * 3;
    if (x < 468)
        x = x + 468;
    else
        x = x * 3;
    if (x < 469)
        x = x + 469;
    else
        x = x * 3;
    if (x < 470)
        x = x + 470;
    else
        x = x * 3;
    if (x < 471)
        x = x + 471;
    else
        x = x * 3;
    if (x < 472)
        x = x + 472;
    else
        x = x * 3;
    if (x < 473)
        x = x + 473;
    else
        x = x * 3;
    if (x < 474)
        x = x + 474;
    else
        x = x * 3;
    if (x < 475)
        x = x + 475;
    else
        x = x * 3;
    if (x < 476)
        x = x + 476;
    else
        x = x * 3;
    if (x < 477)
        x = x + 477;
    else
        x = x * 3;
    if (x < 478)
        x = x + 478;
    else
        x = x * 3;
    if (x < 479)
        x = x + 479;
    else
        x = x * 3;
    if (x < 480)
        x = x + 480;
    else
        x = x * 3;
    if (x < 481)
        x = x + 481;
    else
        x = x * 3;
    if (x < 482)
        x = x + 482;
    else
        x = x * 3;
    if (x < 483)
        x = x + 483;
    else
        x = x * 3;
    if (x < 484)
        x = x + 484;
    else
        x = x * 3;
    if (x < 485)
        x = x + 485;
    else
        x = x * 3;
    if (x < 486)
        x = x + 486;
    else
        x = x * 3;
    if (x < 487)
        x = x + 487;
    else
        x = x * 3;
    if (x < 488)
        x = x + 488;
    else
        x = x * 3;
    if (x < 489)
        x = x + 489;
    else
        x = x * 3;
    if (x < 490)
        x = x + 490;
    else
        x = x * 3;
    if (x < 491)
        x = x + 491;
    else
        x = x * 3;
    if (x < 492)
        x = x + 492;
    else
        x = x * 3;
    if (x < 493)
        x = x + 493;
    else
        x = x * 3;
    if (x < 494)
        x = x + 494;
    else
        x = x * 3;
    if (x < 495)
        x = x + 495;
    else
        x = x * 3;
    if (x < 496)
        x = x + 496;
    else
        x = x * 3;
    if (x < 497)
        x = x + 497;
    else
        x = x * 3;
    if (x < 498)
        x = x + 498;
    else
        x = x * 3;
    if (x < 499)
        x = x + 499;
    else
        x = x * 3;
    if (x < 500)
        x = x + 500;
    else
        x = x * 3;
    if (x < 501)
        x = x + 501;
    else
        x = x * 3;
    if (x < 502)
        x = x + 502;
    else
        x = x * 3;
    if (x < 503)
        x = x + 503;
    else
        x = x * 3;
    if (x < 504)
        x = x + 504;
    else
        x = x * 3;
    if (x < 505)
        x = x + 505;
    else
        x = x * 3;
    if (x < 506)
        x = x + 506;
    else
        x = x * 3;
    if (x < 507)
        x = x + 507;
    else
        x = x * 3;
    if (x < 508)
        x = x + 508;
    else
        x = x * 3;
    if (x < 509)
        x = x + 509;
    else
        x = x * 3;
    if (x < 510)
        x = x + 510;
    else
        x = x * 3;
    if (x < 511)
        x = x + 511;
    else
        x = x * 3;
    if (x < 512)
        x = x + 512;
    else
        x = x * 3;
    if (x < 513)
        x = x + 513;
    else
        x = x * 3;
    if (x < 514)
        x = x + 514;
    else
        x = x * 3;
    if (x < 515)
        x = x + 515;
    else
        x = x * 3;
    if (x < 516)
        x = x + 516;
    else
        x = x * 3;
    if (x < 517)
        x = x + 517;
    else
        x = x * 3;
    if (x < 518)
        x = x + 518;
    else
        x = x * 3;
    if (x < 519)
        x = x + 519;
    else
        x = x * 3;
    if (x < 520)
        x = x + 520;
    else
        x = x * 3;
    if (x < 521)
        x = x + 521;
    else
        x = x * 3;
    if (x < 522)
        x = x + 522;
    else
        x = x * 3;
    if (x < 523)
        x = x + 523;
    else
        x = x * 3;
    if (x < 524)
        x = x + 524;
    else
        x = x * 3;
    if (x < 525)
        x = x + 525;
    else
        x = x * 3;
    if (x < 526)
        x = x + 526;
    else
        x = x * 3;
    if (x < 527)
        x = x + 527;
    else
        x = x * 3;
    if (x < 528)
        x = x + 528;
    else
        x = x * 3;
    if (x < 529)
        x = x + 529;
    else
        x = x * 3;
    if (x < 530)
        x = x + 530;
    else
        x = x * 3;
    if (x < 531)
        x = x + 531;
    else
        x = x * 3;
    if (x < 532)
        x = x + 532;
    else
        x = x * 3;
    if (x < 533)
        x = x + 533;
    else
        x = x * 3;
    if (x < 534)
        x = x + 534;
    else
        x = x * 3;
    if (x < 535)
        x = x + 535;
    else
        x = x * 3;
    if (x < 536)
        x = x + 536;
    else
        x = x * 3;
    if (x < 537)
        x = x + 537;
    else
        x = x * 3;
    if (x < 538)
        x = x + 538;
    else
        x = x * 3;
    if (x < 539)
        x = x + 539;
    else
        x = x * 3;
    if (x < 540)
        x = x + 540;
    else
        x = x * 3;
    if (x < 541)
        x = x + 541;
    else
        x = x * 3;
    if (x < 542)
        x = x + 542;
    else
        x = x * 3;
    if (x < 543)
        x = x + 543;
    else
        x = x * 3;
    if (x < 544)
        x = x + 544;
    else
        x = x * 3;
    if (x < 545)
        x = x + 545;
    else
        x = x * 3;
    if (x < 546)
        x = x + 546;
    else
        x = x * 3;
    if (x < 547)
        x = x + 547;
    else
        x = x * 3;
    if (x < 548)
        x = x + 548;
    else
        x = x * 3;
    if (x < 549)
        x = x + 549;
    else
        x = x * 3;
    if (x < 550)
        x = x + 550;
    else
        x = x * 3;
    if (x < 551)
        x = x + 551;
    else
        x = x * 3;
    if (x < 552)
        x = x + 552;
    else
        x = x * 3;
    if (x < 553)
        x = x + 553;
    else
        x = x * 3;
    if (x < 554)
        x = x + 554;
    else
        x = x * 3;
    if (x < 555)
        x = x + 555;
    else
        x = x * 3;
    if (x < 556)
        x = x + 556;
    else
        x = x * 3;
    if (x < 557)
        x = x + 557;
    else
        x = x * 3;
    if (x < 558)
        x = x + 558;
    else
        x = x * 3;
    if (x < 559)
        x = x + 559;
    else
        x = x * 3;
    if (x < 560)
        x = x + 560;
    else
        x = x * 3;
    if (x < 561)
        x = x + 561;
    else
        x = x * 3;
    if (x < 562)
        x = x + 562;
    else
        x = x * 3;
    if (x < 563)
        x = x + 563;
    else
        x = x * 3;
    if (x < 564)
        x = x + 564;
    else
        x = x * 3;
    if (x < 565)
        x = x + 565;
    else
        x = x * 3;
    if (x < 566)
        x = x + 566;
    else
        x = x * 3;
    if (x < 567)
        x = x + 567;
    else
        x = x * 3;
    if (x < 568)
        x = x + 568;
    else
        x = x * 3;
    if (x < 569)
        x = x + 569;
    else
        x = x * 3;
    if (x < 570)
        x = x + 570;
    else
        x = x * 3;
    if (x < 571)
        x = x + 571;
    else
        x = x * 3;
    if (x < 572)
        x = x + 572;
    else
        x = x * 3;
    if (x < 573)
        x = x + 573;
    else
        x = x * 3;
    if (x < 574)
        x = x + 574;
    else
        x = x * 3;
    if (x < 575)
        x = x + 575;
    else
        x = x * 3;
    if (x < 576)
        x = x + 576;
    else
        x = x * 3;
    if (x < 577)
        x = x + 577;
    else
        x = x * 3;
    if (x < 578)
        x = x + 578;
    else
        x = x * 3;
    if (x < 579)
        x = x + 579;
    else
        x = x * 3;
    if (x < 580)
        x = x + 580;
    else
        x = x * 3;
    if (x < 581)
        x = x + 581;
    else
        x = x * 3;
    if (x < 582)
        x = x + 582;
    else
        x = x * 3;
    if (x < 583)
        x = x + 583;
    else
        x = x * 3;
    if (x < 584)
        x = x + 584;
    else
        x = x * 3;
    if (x < 585)
        x = x + 585;
    else
        x = x * 3;
    if (x < 586)
        x = x + 586;
    else
        x = x * 3;
    if (x < 587)
        x = x + 587;
    else
        x = x * 3;
    if (x < 588)
        x = x + 588;
    else
        x = x * 3;
    if (x < 589)
        x = x + 589;
    else
        x = x * 3;
    if (x < 590)
        x = x + 590;
    else
        x = x * 3;
    if (x < 591)
        x = x + 591;
    else
        x = x * 3;
    if (x < 592)
        x = x + 592;
    else
        x = x * 3;
    if (x < 593)
        x = x + 593;
    else
        x = x * 3;
    if (x < 594)
        x = x + 594;
    else
        x = x * 3;
    if (x < 595)
        x = x + 595;
    else
        x = x * 3;
    if (x < 596)
        x = x + 596;
    else
        x = x * 3;
    if (x < 597)
        x = x + 597;
    else
        x = x * 3;
    if (x < 598)
        x = x + 598;
    else
        x = x * 3;
    if (x < 599)
        x = x + 599;
    else
        x = x * 3;
    if (x < 600)
        x = x + 600;
    else
        x = x * 3;
    if (x < 601)
        x = x + 601;
    else
        x = x * 3;
    if (x < 602)
        x = x + 602;
    else
        x = x * 3;
    if (x < 603)
        x = x + 603;
    else
        x = x * 3;
    if (x < 604)
        x = x + 604;
    else
        x = x * 3;
    if (x < 605)
        x = x + 605;
    else
        x = x * 3;
    if (x < 606)
        x = x + 606;
    else
        x = x * 3;
    if (x < 607)
        x = x + 607;
    else
        x = x * 3;
    if (x < 608)
        x = x + 608;
    else
        x = x * 3;
    if (x < 609)
        x = x + 609;
    else
        x = x * 3;
    if (x < 610)
        x = x + 610;
    else
        x = x * 3;
    if (x < 611)
        x = x + 611;
    else
        x = x * 3;
    if (x < 612)
        x = x + 612;
    else
        x = x * 3;
    if (x < 613)
        x = x + 613;
    else
        x = x * 3;
    if (x < 614)
        x = x + 614;
    else
        x = x * 3;
    if (x < 615)
        x = x + 615;
    else
        x = x * 3;
    if (x < 616)
        x = x + 616;
    else
        x = x * 3;
    if (x < 617)
        x = x + 617;
    else
        x = x * 3;
    if (x < 618)
        x = x + 618;
    else
        x = x * 3;
    if (x < 619)
        x = x + 619;
    else
        x = x * 3;
    if (x < 620)
        x = x + 620;
    else
        x = x * 3;
    if (x < 621)
        x = x + 621;
    else
        x = x * 3;
    if (x < 622)
        x = x + 622;
    else
        x = x * 3;
    if (x < 623)
        x = x + 623;
    else
        x = x * 3;
    if (x < 624)
        x = x + 624;
    else
        x = x * 3;
    if (x < 625)
        x = x + 625;
    else
        x = x * 3;
    if (x < 626)
        x = x + 626;
    else
        x = x * 3;
    if (x < 627)
        x = x + 627;
    else
        x = x * 3;
    if (x < 628)
        x = x + 628;
    else
        x = x * 3;
    if (x < 629)
        x = x + 629;
    else
        x = x * 3;
    if (x < 630)
        x = x + 630;
    else
        x = x * 3;
    if (x < 631)
        x = x + 631;
    else
        x = x * 3;
    if (x < 632)
        x = x + 632;
    else
        x = x * 3;
    if (x < 633)
        x = x + 633;
    else
        x = x * 3;
    if (x < 634)
        x = x + 634;
    else
        x = x * 3;
    if (x < 635)
        x = x + 635;
    else
        x = x * 3;
    if (x < 636)
        x = x + 636;
    else
        x = x * 3;
    if (x < 637)
        x = x + 637;
    else
        x = x * 3;
    if (x < 638)
        x = x + 638;
    else
        x = x * 3;
    if (x < 639)
        x = x + 639;
    else
        x = x * 3;
    if (x < 640)
        x = x + 640;
    else
        x = x * 3;
    if (x < 641)
        x = x + 641;
    else
        x = x * 3;
    if (x < 642)
        x = x + 642;
    else
        x = x * 3;
    if (x < 643)
        x = x + 643;
    else
        x = x * 3;
    if (x < 644)
        x = x + 644;
    else
        x = x * 3;
    if (x < 645)
        x = x + 645;
    else
        x = x * 3;
    if (x < 646)
        x = x + 646;
    else
        x = x * 3;
    if (x < 647)
        x = x + 647;
    else
        x = x * 3;
    if (x < 648)
        x = x + 648;
    else
        x = x * 3;
    if (x < 649)
        x = x + 649;
    else
        x = x * 3;
    if (x < 650)
        x = x + 650;
    else
        x = x * 3;
    if (x < 651)
        x = x + 651;
    else
        x = x * 3;
    if (x < 652)
        x = x + 652;
    else
        x = x * 3;
    if (x < 653)
        x = x + 653;
    else
        x = x * 3;
    if (x < 654)
        x = x + 654;
    else
        x = x * 3;
    if (x < 655)
        x = x + 655;
    else
        x = x * 3;
    if (x < 656)
        x = x + 656;
    else
        x = x * 3;
    if (x < 657)
        x = x + 657;
    else
        x = x * 3;
    if (x < 658)
        x = x + 658;
    else
        x = x * 3;
    if (x < 659)
        x = x + 659;
    else
        x = x * 3;
    if (x < 660)
        x = x + 660;
    else
        x = x * 3;
    if (x < 661)
        x = x + 661;
    else
        x = x * 3;
    if (x < 662)
        x = x + 662;
    else
        x = x * 3;
    if (x < 663)
        x = x + 663;
    else
        x = x * 3;
    if (x < 664)
        x = x + 664;
    else
        x = x * 3;
    if (x < 665)
        x = x + 665;
    else
        x = x * 3;
    if (x < 666)
        x = x + 666;
    else
        x = x * 3;
    if (x < 667)
        x = x + 667;
    else
        x = x * 3;
    if (x < 668)
        x = x + 668;
    else
        x = x * 3;
    if (x < 669)
        x = x + 669;
    else
        x = x * 3;
    if (x < 670)
        x = x + 670;
    else
        x = x * 3;
    if (x < 671)
        x = x + 671;
    else
        x = x * 3;
    if (x < 672)
        x = x + 672;
    else
        x = x * 3;
    if (x < 673)
        x = x + 673;
    else
        x = x * 3;
    if (x < 674)
        x = x + 674;
    else
        x = x * 3;
    if (x < 675)
        x = x + 675;
    else
        x = x * 3;
    if (x < 676)
        x = x + 676;
    else
        x = x * 3;
    if (x < 677)
        x = x + 677;
    else
        x = x * 3;
    if (x < 678)
        x = x + 678;
    else
        x = x * 3;
    if (x < 679)
        x = x + 679;
    else
        x = x * 3;
    if (x < 680)
        x = x + 680;
    else
        x = x * 3;
    if (x < 681)
        x = x + 681;
    else
        x = x * 3;
    if (x < 682)
        x = x + 682;
    else
        x = x * 3;
    if (x < 683)
        x = x + 683;
    else
        x = x * 3;
    if (x < 684)
        x = x + 684;
    else
        x = x * 3;
    if (x < 685)
        x = x + 685;
    else
        x = x * 3;
    if (x < 686)
        x = x + 686;
    else
        x = x * 3;
    if (x < 687)
        x = x + 687;
    else
        x = x * 3;
    if (x < 688)
        x = x + 688;
    else
        x = x * 3;
    if (x < 689)
        x = x + 689;
    else
        x = x * 3;
    if (x < 690)
        x = x + 690;
    else
        x = x * 3;
    if (x < 691)
        x = x + 691;
    else
        x = x * 3;
    if (x < 692)
        x = x + 692;
    else
        x = x * 3;
    if (x < 693)
        x = x + 693;
    else
        x = x * 3;
    if (x < 694)
        x = x + 694;
    else
        x = x * 3;
    if (x < 695)
        x = x + 695;
    else
        x = x * 3;
    if (x < 696)
        x = x + 696;
    else
        x = x * 3;
    if (x < 697)
        x = x + 697;
    else
        x = x * 3;
    if (x < 698)
        x = x + 698;
    else
        x = x * 3;
    if (x < 699)
        x = x + 699;
    else
        x = x * 3;
    if (x < 700)
        x = x + 700;
    else
        x = x * 3;
    if (x < 701)
        x = x + 701;
    else
        x = x * 3;
    if (x < 702)
        x = x + 702;
    else
        x = x * 3;
    if (x < 703)
        x = x + 703;
    else
        x = x * 3;
    if (x < 704)
        x = x + 704;
    else
        x = x * 3;
    if (x < 705)
        x = x + 705;
    else
        x = x * 3;
    if (x < 706)
        x = x + 706;
    else
        x = x * 3;
    if (x < 707)
        x = x + 707;
    else
        x = x * 3;
    if (x < 708)
        x = x + 708;
    else
        x = x * 3;
    if (x < 709)
        x = x + 709;
    else
        x = x * 3;
    if (x < 710)
        x = x + 710;
    else
        x = x * 3;
    if (x < 711)
        x = x + 711;
    else
        x = x * 3;
    if (x < 712)
        x = x + 712;
    else
        x = x * 3;
    if (x < 713)
        x = x + 713;
    else
        x = x * 3;
    if (x < 714)
        x = x + 714;
    else
        x = x * 3;
    if (x < 715)
        x = x + 715;
    else
        x = x * 3;
    if (x < 716)
        x = x + 716;
    else
        x = x * 3;
    if (x < 717)
        x = x + 717;
    else
        x = x * 3;
    if (x < 718)
        x = x + 718;
    else
        x = x * 3;
    if (x < 719)
        x = x + 719;
    else
        x = x * 3;
    if (x < 720)
        x = x + 720;
    else
        x = x * 3;
    if (x < 721)
        x = x + 721;
    else
        x = x * 3;
    if (x < 722)
        x = x + 722;
    else
        x = x * 3;
    if (x < 723)
        x = x + 723;
    else
        x = x * 3;
    if (x < 724)
        x = x + 724;
    else
        x = x * 3;
    if (x < 725)
        x = x + 725;
    else
        x = x * 3;
    if (x < 726)
        x = x + 726;
    else
        x = x * 3;
    if (x < 727)
        x = x + 727;
    else
        x = x * 3;
    if (x < 728)
        x = x + 728;
    else
        x = x * 3;
    if (x < 729)
        x = x + 729;
    else
        x = x * 3;
    if (x < 730)
        x = x + 730;
    else
        x = x * 3;
    if (x < 731)
        x = x + 731;
    else
        x = x * 3;
    if (x < 732)
        x = x + 732;
    else
        x = x * 3;
    if (x < 733)
        x = x + 733;
    else
        x = x * 3;
    if (x < 734)
        x = x + 734;
    else
        x = x * 3;
    if (x < 735)
        x = x + 735;
    else
        x = x * 3;
    if (x < 736)
        x = x + 736;
    else
        x = x * 3;
    if (x < 737)
        x = x + 737;
    else
        x = x * 3;
    if (x < 738)
        x = x + 738;
    else
        x = x * 3;
    if (x < 739)
        x = x + 739;
    else
        x = x * 3;
    if (x < 740)
        x = x + 740;
    else
        x = x * 3;
    if (x < 741)
        x = x + 741;
    else
        x = x * 3;
    if (x < 742)
        x = x + 742;
    else
        x = x * 3;
    if (x < 743)
        x = x + 743;
    else
        x = x * 3;
    if (x < 744)
        x = x + 744;
    else
        x = x * 3;
    if (x < 745)
        x = x + 745;
    else
        x = x * 3;
    if (x < 746)
        x = x + 746;
    else
        x = x * 3;
    if (x < 747)
        x = x + 747;
    else
        x = x * 3;
    if (x < 748)
        x = x + 748;
    else
        x = x * 3;
    if (x < 749)
        x = x + 749;
    else
        x = x * 3;
    if (x < 750)
        x = x + 750;
    else
        x = x * 3;
    if (x < 751)
        x = x + 751;
    else
        x = x * 3;
    if (x < 752)
        x = x + 752;
    else
        x = x * 3;
    if (x < 753)
        x = x + 753;
    else
        x = x * 3;
    if (x < 754)
        x = x + 754;
    else
        x = x * 3;
    if (x < 755)
        x = x + 755;
    else
        x = x * 3;
    if (x < 756)
        x = x + 756;
    else
        x = x * 3;
    if (x < 757)
        x = x + 757;
    else
        x = x * 3;
    if (x < 758)
        x = x + 758;
    else
        x = x * 3;
    if (x < 759)
        x = x + 759;
    else
        x = x * 3;
    if (x < 760)
        x = x + 760;
    else
        x = x * 3;
    if (x < 761)
        x = x + 761;
    else
        x = x * 3;
    if (x < 762)
        x = x + 762;
    else
        x = x * 3;
    if (x < 763)
        x = x + 763;
    else
        x = x * 3;
    if (x < 764)
        x = x + 764;
    else
        x = x * 3;
    if (x < 765)
        x = x + 765;
    else
        x = x * 3;
    if (x < 766)
        x = x + 766;
    else
        x = x * 3;
    if (x < 767)
        x = x + 767;
    else
        x = x * 3;
    if (x < 768)
        x = x + 768;
    else
        x = x * 3;
    if (x < 769)
        x = x + 769;
    else
        x = x * 3;
    if (x < 770)
        x = x + 770;
    else
        x = x * 3;
    if (x < 771)
        x = x + 771;
    else
        x = x * 3;
    if (x < 772)
        x = x + 772;
    else
        x = x * 3;
    if (x < 773)
        x = x + 773;
    else
        x = x * 3;
    if (x < 774)
        x = x + 774;
    else
        x = x * 3;
    if (x < 775)
        x = x + 775;
    else
        x = x * 3;
    if (x < 776)
        x = x + 776;
    else
        x = x * 3;
    if (x < 777)
        x = x + 777;
    else
        x = x * 3;
    if (x < 778)
        x = x + 778;
    else
        x = x * 3;
    if (x < 779)
        x = x + 779;
    else
        x = x * 3;
    if (x < 780)
        x = x + 780;
    else
        x = x * 3;
    if (x < 781)
        x = x + 781;
    else
        x = x * 3;
    if (x < 782)
        x = x + 782;
    else
        x = x * 3;
    if (x < 783)
        x = x + 783;
    else
        x = x * 3;
    if (x < 784)
        x = x + 784;
    else
        x = x * 3;
    if (x < 785)
        x = x + 785;
    else
        x = x * 3;
    if (x < 786)
        x = x + 786;
    else
        x = x * 3;
    if (x < 787)
        x = x + 787;
    else
        x = x * 3;
    if (x < 788)
        x = x + 788;
    else
        x = x * 3;
    if (x < 789)
        x = x + 789;
    else
        x = x * 3;
    if (x < 790)
        x = x + 790;
    else
        x = x * 3;
    if (x < 791)
        x = x + 791;
    else
        x = x * 3;
    if (x < 792)
        x = x + 792;
    else
        x = x * 3;
    if (x < 793)
        x = x + 793;
    else
        x = x * 3;
    if (x < 794)
        x = x + 794;
    else
        x = x * 3;
    if (x < 795)
        x = x + 795;
    else
        x = x * 3;
    if (x < 796)
        x = x + 796;
    else
        x = x * 3;
    if (x < 797)
        x = x + 797;
    else
        x = x * 3;
    if (x < 798)
        x = x + 798;
    else
        x = x * 3;
    if (x < 799)
        x = x + 799;
    else
        x = x * 3;
    if (x < 800)
        x = x + 800;
    else
        x = x * 3;
    if (x < 801)
        x = x + 801;
    else
        x = x * 3;
    if (x < 802)
        x = x + 802;
    else
        x = x * 3;
    if (x < 803)
        x = x + 803;
    else
        x = x * 3;
    if (x < 804)
        x = x + 804;
    else
        x = x * 3;
    if (x < 805)
        x = x + 805;
    else
        x = x * 3;
    if (x < 806)
        x = x + 806;
    else
        x = x * 3;
    if (x < 807)
        x = x + 807;
    else
        x = x * 3;
    if (x < 808)
        x = x + 808;
    else
        x = x * 3;
    if (x < 809)
        x = x + 809;
    else
        x = x * 3;
    if (x < 810)
        x = x + 810;
    else
        x = x * 3;
    if (x < 811)
        x = x + 811;
    else
        x = x * 3;
    if (x < 812)
        x = x + 812;
    else
        x = x * 3;
    if (x < 813)
        x = x + 813;
    else
        x = x * 3;
    if (x < 814)
        x = x + 814;
    else
        x = x * 3;
    if (x < 815)
        x = x + 815;
    else
        x = x * 3;
    if (x < 816)
        x = x + 816;
    else
        x = x * 3;
    if (x < 817)
        x = x + 817;
    else
        x = x * 3;
    if (x < 818)
        x = x + 818;
    else
        x = x * 3;
    if (x < 819)
        x = x + 819;
    else
        x = x * 3;
    if (x < 820)
        x = x + 820;
    else
        x = x * 3;
    if (x < 821)
        x = x + 821;
    else
        x = x * 3;
    if (x < 822)
        x = x + 822;
    else
        x = x * 3;
    if (x < 823)
        x = x + 823;
    else
        x = x * 3;
    if (x < 824)
        x = x + 824;
    else
        x = x * 3;
    if (x < 825)
        x = x + 825;
    else
        x = x * 3;
    if (x < 826)
        x = x + 826;
    else
        x = x * 3;
    if (x < 827)
        x = x + 827;
    else
        x = x * 3;
    if (x < 828)
        x = x + 828;
    else
        x = x * 3;
    if (x < 829)
        x = x + 829;
    else
        x = x * 3;
    if (x < 830)
        x = x + 830;
    else
        x = x * 3;
    if (x < 831)
        x = x + 831;
    else
        x = x * 3;
    if (x < 832)
        x = x + 832;
    else
        x = x * 3;
    if (x < 833)
        x = x + 833;
    else
        x = x * 3;
    if (x < 834)
        x = x + 834;
    else
        x = x * 3;
    if (x < 835)
        x = x + 835;
    else
        x = x * 3;
    if (x < 836)
        x = x + 836;
    else
        x = x * 3;
    if (x < 837)
        x = x + 837;
    else
        x = x * 3;
    if (x < 838)
        x = x + 838;
    else
        x = x * 3;
    if (x < 839)
        x = x + 839;
    else
        x = x * 3;
    if (x < 840)
        x = x + 840;
    else
        x = x * 3;
    if (x < 841)
        x = x + 841;
    else
        x = x * 3;
    if (x < 842)
        x = x + 842;
    else
        x = x * 3;
    if (x < 843)
        x = x + 843;
    else
        x = x * 3;
    if (x < 844)
        x = x + 844;
    else
        x = x * 3;
    if (x < 845)
        x = x + 845;
    else
        x = x * 3;
    if (x < 846)
        x = x + 846;
    else
        x = x * 3;
    if (x < 847)
        x = x + 847;
    else
        x = x * 3;
    if (x < 848)
        x = x + 848;
    else
        x = x * 3;
    if (x < 849)
        x = x + 849;
    else
        x = x * 3;
    if (x < 850)
        x = x + 850;
    else
        x = x * 3;
    if (x < 851)
        x = x + 851;
    else
        x = x * 3;
    if (x < 852)
        x = x + 852;
    else
        x = x * 3;
    if (x < 853)
        x = x + 853;
    else
        x = x * 3;
    if (x < 854)
        x = x + 854;
    else
        x = x * 3;
    if (x < 855)
        x = x + 855;
    else
        x = x * 3;
    if (x < 856)
        x = x + 856;
    else
        x = x * 3;
    if (x < 857)
        x = x + 857;
    else
        x = x * 3;
    if (x < 858)
        x = x + 858;
    else
        x = x * 3;
    if (x < 859)
        x = x + 859;
    else
        x = x * 3;
    if (x < 860)
        x = x + 860;
    else
        x = x * 3;
    if (x < 861)
        x = x + 861;
    else
        x = x * 3;
    if (x < 862)
        x = x + 862;
    else
        x = x * 3;
    if (x < 863)
        x = x + 863;
    else
        x = x * 3;
    if (x < 864)
        x = x + 864;
    else
        x = x * 3;
    if (x < 865)
        x = x + 865;
    else
        x = x * 3;
    if (x < 866)
        x = x + 866;
    else
        x = x * 3;
    if (x < 867)
        x = x + 867;
    else
        x = x * 3;
    if (x < 868)
        x = x + 868;
    else
        x = x * 3;
    if (x < 869)
        x = x + 869;
    else
        x = x * 3;
    if (x < 870)
        x = x + 870;
    else
        x = x * 3;
    if (x < 871)
        x = x + 871;
    else
        x = x * 3;
    if (x < 872)
        x = x + 872;
    else
        x = x * 3;
    if (x < 873)
        x = x + 873;
    else
        x = x * 3;
    if (x < 874)
        x = x + 874;
    else
        x = x * 3;
    if (x < 875)
        x = x + 875;
    else
        x = x * 3;
    if (x < 876)
        x = x + 876;
    else
        x = x * 3;
    if (x < 877)
        x = x + 877;
    else
        x = x * 3;
    if (x < 878)
        x = x + 878;
    else
        x = x * 3;
    if (x < 879)
        x = x + 879;
    else
        x = x * 3;
    if (x < 880)
        x = x + 880;
    else
        x = x * 3;
    if (x < 881)
        x = x + 881;
    else
        x = x * 3;
    if (x < 882)
        x = x + 882;
    else
        x = x * 3;
    if (x < 883)
        x = x + 883;
    else
        x = x * 3;
    if (x < 884)
        x = x + 884;
    else
        x = x * 3;
    if (x < 885)
        x = x + 885;
    else
        x = x * 3;
    if (x < 886)
        x = x + 886;
    else
        x = x * 3;
    if (x < 887)
        x = x + 887;
    else
        x = x * 3;
    if (x < 888)
        x = x + 888;
    else
        x = x * 3;
    if (x < 889)
        x = x + 889;
    else
        x = x * 3;
    if (x < 890)
        x = x + 890;
    else
        x = x * 3;
    if (x < 891)
        x = x + 891;
    else
        x = x * 3;
    if (x < 892)
        x = x + 892;
    else
        x = x * 3;
    if (x < 893)
        x = x + 893;
    else
        x = x * 3;
    if (x < 894)
        x = x + 894;
    else
        x = x * 3;
    if (x < 895)
        x = x + 895;
    else
        x = x * 3;
    if (x < 896)
        x = x + 896;
    else
        x = x * 3;
    if (x < 897)
        x = x + 897;
    else
        x = x * 3;
    if (x < 898)
        x = x + 898;
    else
        x = x * 3;
    if (x < 899)
        x = x + 899;
    else
        x = x * 3;
    if (x < 900)
        x = x + 900;
    else
        x = x * 3;
    if (x < 901)
        x = x + 901;
    else
        x = x * 3;
    if (x < 902)
        x = x + 902;
    else
        x = x * 3;
    if (x < 903)
        x = x + 903;
    else
        x = x * 3;
    if (x < 904)
        x = x + 904;
    else
        x = x * 3;
    if (x < 905)
        x = x + 905;
    else
        x = x * 3;
    if (x < 906)
        x = x + 906;
    else
        x = x * 3;
    if (x < 907)
        x = x + 907;
    else
        x = x * 3;
    if (x < 908)
        x = x + 908;
    else
        x = x * 3;
    if (x < 909)
        x = x + 909;
    else
        x = x * 3;
    if (x < 910)
        x = x + 910;
    else
        x = x * 3;
    if (x < 911)
        x = x + 911;
    else
        x = x * 3;
    if (x < 912)
        x = x + 912;
    else
        x = x * 3;
    if (x < 913)
        x = x + 913;
    else
        x = x * 3;
    if (x < 914)
        x = x + 914;
    else
        x = x * 3;
    if (x < 915)
        x = x + 915;
    else
        x = x * 3;
    if (x < 916)
        x = x + 916;
    else
        x = x * 3;
    if (x < 917)
        x = x + 917;
    else
        x = x * 3;
    if (x < 918)
        x = x + 918;
    else
        x = x * 3;
    if (x < 919)
        x = x + 919;
    else
        x = x * 3;
    if (x < 920)
        x = x + 920;
    else
        x = x * 3;
    if (x < 921)
        x = x + 921;
    else
        x = x * 3;
    if (x < 922)
        x = x + 922;
    else
        x = x * 3;
    if (x < 923)
        x = x + 923;
    else
        x = x * 3;
    if (x < 924)
        x = x + 924;
    else
        x = x * 3;
    if (x < 925)
        x = x + 925;
    else
        x = x * 3;
    if (x < 926)
        x = x + 926;
    else
        x = x * 3;
    if (x < 927)
        x = x + 927;
    else
        x = x * 3;
    if (x < 928)
        x = x + 928;
    else
        x = x * 3;
    if (x < 929)
        x = x + 929;
    else
        x = x * 3;
    if (x < 930)
        x = x + 930;
    else
        x = x * 3;
    if (x < 931)
        x = x + 931;
    else
        x = x * 3;
    if (x < 932)
        x = x + 932;
    else
        x = x * 3;
    if (x < 933)
        x = x + 933;
    else
        x = x * 3;
    if (x < 934)
        x = x + 934;
    else
        x = x * 3;
    if (x < 935)
        x = x + 935;
    else
        x = x * 3;
    if (x < 936)
        x = x + 936;
    else
        x = x * 3;
    if (x < 937)
        x = x + 937;
    else
        x = x * 3;
    if (x < 938)
        x = x + 938;
    else
        x = x * 3;
    if (x < 939)
        x = x + 939;
    else
        x = x * 3;
    if (x < 940)
        x = x + 940;
    else
        x = x * 3;
    if (x < 941)
        x = x + 941;
    else
        x = x * 3;
    if (x < 942)
        x = x + 942;
    else
        x = x * 3;
    if (x < 943)
        x = x + 943;
    else
        x = x * 3;
    if (x < 944)
        x = x + 944;
    else
        x = x * 3;
    if (x < 945)
        x = x + 945;
    else
        x = x * 3;
    if (x < 946)
        x = x + 946;
    else
        x = x * 3;
    if (x < 947)
        x = x + 947;
    else
        x = x * 3;
    if (x < 948)
        x = x + 948;
    else
        x = x * 3;
    if (x < 949)
        x = x + 949;
    else
        x = x * 3;
    if (x < 950)
        x = x + 950;
    else
        x = x * 3;
    if (x < 951)
        x = x + 951;
    else
        x = x * 3;
    if (x < 952)
        x = x + 952;
    else
        x = x * 3;
    if (x < 953)
        x = x + 953;
    else
        x = x * 3;
    if (x < 954)
        x = x + 954;
    else
        x = x * 3;
    if (x < 955)
        x = x + 955;
    else
        x = x * 3;
    if (x < 956)
        x = x + 956;
    else
        x = x * 3;
    if (x < 957)
        x = x + 957;
    else
        x = x * 3;
    if (x < 958)
        x = x + 958;
    else
        x = x * 3;
    if (x < 959)
        x = x + 959;
    else
        x = x * 3;
    if (x < 960)
        x = x + 960;
    else
        x = x * 3;
    if (x < 961)
        x = x + 961;
    else
        x = x * 3;
    if (x < 962)
        x = x + 962;
    else
        x = x * 3;
    if (x < 963)
        x = x + 963;
    else
        x = x * 3;
    if (x < 964)
        x = x + 964;
    else
        x = x * 3;
    if (x < 965)
        x = x + 965;
    else
        x = x * 3;
    if (x < 966)
        x = x + 966;
    else
        x = x * 3;
    if (x < 967)
        x = x + 967;
    else
        x = x * 3;
    if (x < 968)
        x = x + 968;
    else
        x = x * 3;
    if (x < 969)
        x = x + 969;
    else
        x = x * 3;
    if (x < 970)
        x = x + 970;
    else
        x = x * 3;
    if (x < 971)
        x = x + 971;
    else
        x = x * 3;
    if (x < 972)
        x = x + 972;
    else
        x = x * 3;
    if (x < 973)
        x = x + 973;
    else
        x = x * 3;
    if (x < 974)
        x = x + 974;
    else
        x = x * 3;
    if (x < 975)
        x = x + 975;
    else
        x = x * 3;
    if (x < 976)
        x = x + 976;
    else
        x = x * 3;
    if (x < 977)
        x = x + 977;
    else
        x = x * 3;
    if (x < 978)
        x = x + 978;
    else
        x = x * 3;
    if (x < 979)
        x = x + 979;
    else
        x = x * 3;
    if (x < 980)
        x = x + 980;
    else
        x = x * 3;
    if (x < 981)
        x = x + 981;
    else
        x = x * 3;
    if (x < 982)
        x = x + 982;
    else
        x = x * 3;
    if (x < 983)
        x = x + 983;
    else
        x = x * 3;
    if (x < 984)
        x = x + 984;
    else
        x = x * 3;
    if (x < 985)
        x = x + 985;
    else
        x = x * 3;
    if (x < 986)
        x = x + 986;
    else
        x = x * 3;
    if (x < 987)
        x = x + 987;
    else
        x = x * 3;
    if (x < 988)
        x = x + 988;
    else
        x = x * 3;
    if (x < 989)
        x = x + 989;
    else
        x = x * 3;
    if (x < 990)
        x = x + 990;
    else
        x = x * 3;
    if (x < 991)
        x = x + 991;
    else
        x = x * 3;
    if (x < 992)
        x = x + 992;
    else
        x = x * 3;
    if (x < 993)
        x = x + 993;
    else
        x = x * 3;
    if (x < 994)
        x = x + 994;
    else
        x = x * 3;
    if (x < 995)
        x = x + 995;
    else
        x = x * 3;
    if (x < 996)
        x = x + 996;
    else
        x = x * 3;
    if (x < 997)
        x = x + 997;
    else
        x = x * 3;
    if (x < 998)
        x = x + 998;
    else
        x = x * 3;
    if (x < 999)
        x = x + 999;
    else
        x = x * 3;
    return x;
}

int main(void)
{
    return diamonds(1) & 1;
}
