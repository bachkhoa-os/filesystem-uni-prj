#include "extinspect.h"

#include <errno.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

static int finish_report(const char *path)
{
    if (fflush(stdout) == EOF || ferror(stdout)) {
        report_error("write report to stdout for", path, errno);
        return 2;
    }
    return 0;
}

static int run_live(const char *path)
{
    struct file_meta meta;
    struct file_mapping mapping;
    const char *operation = read_live(path, &meta, &mapping);
    if (operation != NULL) {
        report_error(operation, path, errno);
        return 2;
    }

    report_live(stdout, path, &meta, &mapping);
    free(mapping.ranges);
    int status = finish_report(path);
    if (status != 0)
        return status;
    if (mapping.status == MAPPING_FAILED) {
        report_error("read complete FIEMAP for", path, mapping.error);
        return 2;
    }
    return 0;
}

static int run_image(const char *path, const char *file)
{
    struct image_result result;
    struct image_error error;
    int status = inspect_image(path, file, &result, &error);
    if (status != 0) {
        report_image_error(path, file, &error);
        return status;
    }
    report_image(stdout, file, &result);
    free(result.mapping.ranges);
    return finish_report(path);
}

int main(int argc, char *argv[])
{
    setlocale(LC_CTYPE, "");
    if (argc == 3 && strcmp(argv[1], "live") == 0)
        return run_live(argv[2]);
    if (argc == 4 && strcmp(argv[1], "image") == 0)
        return run_image(argv[2], argv[3]);

    report_usage(stderr);
    return 1;
}
