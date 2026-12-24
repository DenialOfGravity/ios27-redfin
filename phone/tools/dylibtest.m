// dylibtest PATH: load a library in this process and walk what libobjc made of it (tools/dsc-relink.py, FS-07).
// Uses every class, method, type string and protocol the image has, so a wrong relink faults here and not in a daemon.
#include <dlfcn.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	if (argc < 2) {
		return 2;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (!h) {
		printf("dlopen: %s\n", dlerror());
		return 1;
	}
	printf("loaded\n");
	unsigned n = 0, methods = 0, ivars = 0, props = 0, protos = 0, bad = 0;
	Dl_info di = {0};
	void *sym = argc > 2 ? dlsym(h, argv[2]) : NULL;
	if (argc > 2) {
		printf("%s = %p\n", argv[2], sym);
	}
	const char *image = argv[1];
	if (sym && dladdr(sym, &di)) {
		image = di.dli_fname;
	}
	const char **names = objc_copyClassNamesForImage(image, &n);
	printf("image %s: %u classes\n", image, n);
	for (unsigned i = 0; i < n; i++) {
		Class c = objc_getClass(names[i]);      // realizes it
		if (!c) {
			printf("  no class %s\n", names[i]);
			bad++;
			continue;
		}
		for (int meta = 0; meta < 2; meta++) {
			Class k = meta ? object_getClass(c) : c;
			unsigned m = 0;
			Method *l = class_copyMethodList(k, &m);
			for (unsigned j = 0; j < m; j++) {
				SEL s = method_getName(l[j]);
				const char *t = method_getTypeEncoding(l[j]);
				Dl_info d = {0};
				if (s != sel_registerName(sel_getName(s)) || !t || !strlen(t) ||
				    !dladdr((void *)method_getImplementation(l[j]), &d) || strcmp(d.dli_fname, image) != 0 ||
				    class_getMethodImplementation(k, s) != method_getImplementation(l[j])) {
					printf("  bad method %s %s (%s)\n", names[i], sel_getName(s), d.dli_fname ? d.dli_fname : "?");
					bad++;
				}
			}
			methods += m;
		}
		unsigned x = 0;
		class_copyIvarList(c, &x);
		ivars += x;
		class_copyPropertyList(c, &x);
		props += x;
		Protocol *__unsafe_unretained *pl = class_copyProtocolList(c, &x);
		for (unsigned j = 0; j < x; j++) {
			if (pl[j] != objc_getProtocol(protocol_getName(pl[j]))) {
				printf("  protocol of %s: %s is not the registered one\n", names[i], protocol_getName(pl[j]));
				bad++;
			}
		}
		protos += x;
		printf("  %s : %s size %zu\n", names[i], class_getName(class_getSuperclass(c)), class_getInstanceSize(c));
	}
	printf("%u methods, %u ivars, %u properties, %u protocol uses, %u bad\n", methods, ivars, props, protos, bad);
	return bad != 0;
}
