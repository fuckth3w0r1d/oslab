#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
void print(const char * s)
{
	write(1,s,strlen(s));
}

int main()
{
	char name[31] = {};
	print("give a name to your dog: \n");
	int n = read(0, name, 30);
	if (n<0 || n > 30){
		print("it seems that your dog's name is crazy.\n");
	}
	else{
		print("hey! ");
		write(1,name,n);
	}
	write(1,"\n",1);
	print(" *               ii.                                         ;9ABH,\n");          
	print(" *              SA391,                                    .r9GG35&G\n");          
	print(" *              &#ii13Gh;                               i3X31i;:,rB1 \n");       
	print(" *              iMs,:,i5895,                         .5G91:,:;:s1:8A     \n");    
	print(" *               33::::,,;5G5,                     ,58Si,,:::,sHX;iH1       \n"); 
	print(" *                Sr.,:;rs13BBX35hh11511h5Shhh5S3GAXS:.,,::,,1AG3i,GG        \n");
	print(" *                .G51S511sr;;iiiishS8G89Shsrrsh59S;.,,,,,..5A85Si,h8        \n");
	print(" *               :SB9s:,............................,,,.,,,SASh53h,1G.       \n");
	print(" *            .r18S;..,,,,,,,,,,,,,,,,,,,,,,,,,,,,,....,,.1H315199,rX,       \n");
	print(" *          ;S89s,..,,,,,,,,,,,,,,,,,,,,,,,....,,.......,,,;r1ShS8,;Xi       \n");
	print(" *        i55s:.........,,,,,,,,,,,,,,,,.,,,......,.....,,....r9&5.:X1       \n");
	print(" *       59;.....,.     .,,,,,,,,,,,...        .............,..:1;.:&s       \n");
	print(" *      s8,..;53S5S3s.   .,,,,,,,.,..      i15S5h1:.........,,,..,,:99       \n");
	print(" *      93.:39s:rSGB@A;  ..,,,,.....    .SG3hhh9G&BGi..,,,,,,,,,,,,.,83      \n");
	print(" *      G5.G8  9#@@@@@X. .,,,,,,.....  iA9,.S&B###@@Mr...,,,,,,,,..,.;Xh     \n");
	print(" *      Gs.X8 S@@@@@@@B:..,,,,,,,,,,. rA1 ,A@@@@@@@@@H:........,,,,,,.iX:    \n");
	print(" *     ;9. ,8A#@@@@@@#5,.,,,,,,,,,... 9A. 8@@@@@@@@@@M;    ....,,,,,,,,S8    \n");
	print(" *     X3    iS8XAHH8s.,,,,,,,,,,...,..58hH@@@@@@@@@Hs       ...,,,,,,,:Gs   \n");
	print(" *    r8,        ,,,...,,,,,,,,,,.....  ,h8XABMMHX3r.          .,,,,,,,.rX:  \n");
	print(" *   :9, .    .:,..,:;;;::,.,,,,,..          .,,.               ..,,,,,,.59  \n");
	print(" *  .Si      ,:.i8HBMMMMMB&5,....                    .            .,,,,,.sMr \n");
	print(" *  SS       :: h@@@@@@@@@@#; .                     ...  .         ..,,,,iM5 \n");
	print(" *  91  .    ;:.,1&@@@@@@MXs.                            .          .,,:,:&S \n");
	print(" *  hS ....  .:;,,,i3MMS1;..,..... .  .     ...                     ..,:,.99 \n");
	print(" *  ,8; ..... .,:,..,8Ms:;,,,...                                     .,::.83 \n");
	print(" *   s&: ....  .sS553B@@HX3s;,.    .,;13h.                            .:::&1 \n");
	print(" *    SXr  .  ...;s3G99XA&X88Shss11155hi.                             ,;:h&, \n");
	print(" *     iH8:  . ..   ,;iiii;,::,,,,,.                                 .;irHA  \n");
	print(" *      ,8X5;   .     .......                                       ,;iihS8Gi\n");
	print(" *         1831,                                                 .,;irrrrrs&@\n");
	print(" *           ;5A8r.                                            .:;iiiiirrss1H\n");
	print(" *             :X@H3s.......                                .,:;iii;iiiiirsrh\n");
	print(" *              r#h:;,...,,.. .,,:;;;;;:::,...              .:;;;;;;iiiirrss1\n");
	print(" *             ,M8 ..,....,.....,,::::::,,...         .     .,;;;iiiiiirss11h\n");
	print(" *             8B;.,,,,,,,.,.....          .           ..   .:;;;;iirrsss111h\n");
	print(" *            i@5,:::,,,,,,,,.... .                   . .:::;;;;;irrrss111111\n");
	print(" *            9Bi,:,,,,......                        ..r91;;;;;iirrsss1ss1111\n");
	return 0;
}
