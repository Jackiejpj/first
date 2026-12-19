#include "kernel/types.h"
#include "user/user.h"


int main(void)
{
	char buf[128];
	int n;
	 while ((n = read(0, buf, sizeof(buf))) > 0) {
	 if (write(1, buf, n) != n) {
		 exit(1);
       	 }
    }
}
