#include "core/doctor_plan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <strsafe.h>

void wt_doctor_plan_init(WT_DoctorPlan *plan)
{
    if (plan == NULL) {
        return;
    }
    ZeroMemory(plan, sizeof(*plan));
}

static const char *wt_doctor_severity_name(WT_Severity severity)
{
    switch (severity) {
    case WT_SEVERITY_INFO:     return "info";
    case WT_SEVERITY_LOW:      return "low";
    case WT_SEVERITY_MEDIUM:   return "medium";
    case WT_SEVERITY_HIGH:     return "high";
    case WT_SEVERITY_CRITICAL: return "critical";
    default:                   return "info";
    }
}

static const char *wt_doctor_risk_name(WT_Risk risk)
{
    switch (risk) {
    case WT_RISK_NONE:   return "none";
    case WT_RISK_LOW:    return "low";
    case WT_RISK_MEDIUM: return "medium";
    case WT_RISK_HIGH:   return "high";
    default:             return "none";
    }
}

const char *wt_doctor_group_name(WT_DoctorGroup group)
{
    switch (group) {
    case WT_DOCTOR_GROUP_MEASURED:  return "measured";
    case WT_DOCTOR_GROUP_ADVISORY:  return "advisory";
    case WT_DOCTOR_GROUP_APPLYABLE: return "applyable";
    default:                        return "advisory";
    }
}

int wt_doctor_step_is_applyable(const WT_Recommendation *rec)
{
    if (rec == NULL || rec->action[0] == '\0') {
        return 0;
    }
    if (strcmp(rec->id, "WT-POWER-001") == 0 ||
        strcmp(rec->id, "WT-POWER-002") == 0 ||
        strcmp(rec->id, "WT-POWER-MODE-001") == 0 ||
        strcmp(rec->id, "WT-POWER-MODE-002") == 0) {
        return 1;
    }
    if (strncmp(rec->action, "wintune apply WT-STARTUP-001", 27) == 0 ||
        strncmp(rec->action, "wintune apply WT-STARTUP-002", 27) == 0 ||
        strncmp(rec->action, "wintune apply WT-STARTUP-DISABLE", 31) == 0 ||
        strncmp(rec->action, "wintune apply WT-STARTUP-DELAY", 29) == 0 ||
        strncmp(rec->action, "wintune apply WT-TASK-DISABLE", 28) == 0 ||
        strncmp(rec->action, "wintune apply WT-TASK-DELAY", 26) == 0) {
        return 1;
    }
    return 0;
}

WT_DoctorGroup wt_doctor_step_group(const WT_Recommendation *rec)
{
    const char *id;

    if (wt_doctor_step_is_applyable(rec)) {
        return WT_DOCTOR_GROUP_APPLYABLE;
    }
    if (rec == NULL) {
        return WT_DOCTOR_GROUP_ADVISORY;
    }
    id = rec->id;
    /* Live sample / sensor / boot measurements (still review-only). */
    if (strncmp(id, "WT-MEMORY-", 10) == 0 ||
        strncmp(id, "WT-DISK-", 8) == 0 ||
        strncmp(id, "WT-CPU-", 7) == 0 ||
        strncmp(id, "WT-GPU-", 7) == 0 ||
        strncmp(id, "WT-BOOT-", 8) == 0 ||
        strncmp(id, "WT-AUDIO-", 9) == 0 ||
        strncmp(id, "WT-SEARCH-", 10) == 0 ||
        strncmp(id, "WT-RELIABILITY-", 15) == 0 ||
        strncmp(id, "WT-MAINT-", 9) == 0 ||
        strcmp(id, "WT-STARTUP-001") == 0 ||
        strcmp(id, "WT-POWER-003") == 0 ||
        strcmp(id, "WT-POWER-004") == 0) {
        return WT_DOCTOR_GROUP_MEASURED;
    }
    return WT_DOCTOR_GROUP_ADVISORY;
}

/* Lower = earlier in the guided sequence. */
static int wt_doctor_category_rank(const char *id)
{
    if (id == NULL) {
        return 90;
    }
    if (strncmp(id, "WT-BLOCKER-", 11) == 0) {
        return 10;
    }
    if (strncmp(id, "WT-UPDATE-", 10) == 0) {
        return 15;
    }
    if (strncmp(id, "WT-POWER-", 9) == 0) {
        return 20;
    }
    if (strncmp(id, "WT-MEMORY-", 10) == 0 || strncmp(id, "WT-DISK-", 8) == 0 ||
        strncmp(id, "WT-CPU-", 7) == 0 || strncmp(id, "WT-GPU-", 7) == 0 ||
        strncmp(id, "WT-RELIABILITY-", 15) == 0 ||
        strncmp(id, "WT-MAINT-", 9) == 0) {
        return 30;
    }
    if (strncmp(id, "WT-BOOT-", 8) == 0) {
        return 40;
    }
    if (strncmp(id, "WT-STARTUP-", 11) == 0) {
        return 50;
    }
    if (strncmp(id, "WT-UNINSTALL-", 13) == 0) {
        return 55;
    }
    if (strncmp(id, "WT-TASK-", 8) == 0) {
        return 60;
    }
    return 80;
}

static int wt_doctor_step_less(const WT_DoctorPlanStep *a,
                               const WT_DoctorPlanStep *b)
{
    /* Phase 76: measured -> advisory -> applyable. */
    if (a->group != b->group) {
        return a->group < b->group;
    }
    {
        int ra = wt_doctor_category_rank(a->rec_id);
        int rb = wt_doctor_category_rank(b->rec_id);
        if (ra != rb) {
            return ra < rb;
        }
    }
    if (a->severity != b->severity) {
        return a->severity > b->severity;
    }
    if (a->applyable != b->applyable) {
        return a->applyable > b->applyable;
    }
    return strcmp(a->rec_id, b->rec_id) < 0;
}

static void wt_doctor_fill_note(WT_DoctorPlanStep *step)
{
    if (step->applyable) {
        StringCchPrintfA(step->note, sizeof(step->note),
                         "Confirm this apply separately"
                         "%s. Preview with --dry-run first if unsure.",
                         step->requires_admin ? " (admin required)" : "");
    } else if (step->group == WT_DOCTOR_GROUP_MEASURED) {
        StringCchCopyA(step->note, sizeof(step->note),
                       "Measured finding - review only. No automatic apply.");
    } else {
        StringCchCopyA(step->note, sizeof(step->note),
                       "Advisory - review only. Follow the command; no "
                       "automatic apply.");
    }
}

static void wt_doctor_assign_depends(WT_DoctorPlan *plan)
{
    const char *last_blocker = NULL;
    const char *last_power = NULL;
    const char *last_startup = NULL;

    for (size_t i = 0; i < plan->count; ++i) {
        WT_DoctorPlanStep *s = &plan->steps[i];
        s->depends_on[0] = '\0';

        if (strncmp(s->rec_id, "WT-UPDATE-", 10) == 0 && last_blocker != NULL) {
            StringCchCopyA(s->depends_on, sizeof(s->depends_on), last_blocker);
        } else if (strncmp(s->rec_id, "WT-POWER-", 9) == 0 &&
                   last_blocker != NULL) {
            StringCchCopyA(s->depends_on, sizeof(s->depends_on), last_blocker);
        } else if (strncmp(s->rec_id, "WT-STARTUP-", 11) == 0) {
            if (last_power != NULL) {
                StringCchCopyA(s->depends_on, sizeof(s->depends_on), last_power);
            } else if (last_blocker != NULL) {
                StringCchCopyA(s->depends_on, sizeof(s->depends_on),
                               last_blocker);
            }
        } else if (strncmp(s->rec_id, "WT-TASK-", 8) == 0) {
            if (last_startup != NULL) {
                StringCchCopyA(s->depends_on, sizeof(s->depends_on),
                               last_startup);
            } else if (last_power != NULL) {
                StringCchCopyA(s->depends_on, sizeof(s->depends_on), last_power);
            }
        } else if (strncmp(s->rec_id, "WT-BOOT-", 8) == 0 &&
                   last_startup != NULL) {
            StringCchCopyA(s->depends_on, sizeof(s->depends_on), last_startup);
        }

        if (strncmp(s->rec_id, "WT-BLOCKER-", 11) == 0) {
            last_blocker = s->rec_id;
        } else if (strncmp(s->rec_id, "WT-POWER-", 9) == 0 && s->applyable) {
            last_power = s->rec_id;
        } else if (strncmp(s->rec_id, "WT-STARTUP-", 11) == 0) {
            last_startup = s->rec_id;
        }
    }
}

/* Prefer first applyable step; else first plan step (measured/advisory). */
static void wt_doctor_pick_next(WT_DoctorPlan *plan)
{
    const WT_DoctorPlanStep *pick = NULL;

    plan->next_command[0] = '\0';
    plan->next_rec_id[0] = '\0';
    plan->next_applyable = 0;

    for (size_t i = 0; i < plan->count; ++i) {
        if (plan->steps[i].applyable) {
            pick = &plan->steps[i];
            break;
        }
    }
    if (pick == NULL && plan->count > 0) {
        pick = &plan->steps[0];
    }
    if (pick == NULL || pick->command[0] == '\0') {
        return;
    }
    StringCchCopyA(plan->next_command, sizeof(plan->next_command),
                   pick->command);
    StringCchCopyA(plan->next_rec_id, sizeof(plan->next_rec_id), pick->rec_id);
    plan->next_applyable = pick->applyable;
}

WT_Result wt_doctor_plan_build(const WT_RecommendationList *recs,
                               WT_DoctorPlan *out)
{
    if (recs == NULL || out == NULL) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    wt_doctor_plan_init(out);

    for (size_t i = 0; i < recs->count && out->count < WT_MAX_DOCTOR_STEPS; ++i) {
        const WT_Recommendation *r = &recs->items[i];
        WT_DoctorPlanStep *s = &out->steps[out->count];
        ZeroMemory(s, sizeof(*s));
        StringCchCopyA(s->rec_id, sizeof(s->rec_id), r->id);
        StringCchCopyA(s->title, sizeof(s->title), r->title);
        StringCchCopyA(s->command, sizeof(s->command), r->action);
        s->severity = r->severity;
        s->risk = r->risk;
        s->requires_admin = r->requires_admin;
        s->rollback_available = r->rollback_available;
        s->confidence_percent = r->confidence_percent;
        StringCchCopyA(s->confidence_basis, sizeof(s->confidence_basis),
                       r->confidence_basis);
        s->applyable = wt_doctor_step_is_applyable(r);
        s->group = wt_doctor_step_group(r);
        wt_doctor_fill_note(s);
        if (s->group == WT_DOCTOR_GROUP_APPLYABLE) {
            out->applyable_count++;
        } else if (s->group == WT_DOCTOR_GROUP_MEASURED) {
            out->measured_count++;
            out->review_count++;
        } else {
            out->advisory_count++;
            out->review_count++;
        }
        out->count++;
    }

    for (size_t i = 1; i < out->count; ++i) {
        WT_DoctorPlanStep key = out->steps[i];
        size_t j = i;
        while (j > 0 && wt_doctor_step_less(&key, &out->steps[j - 1])) {
            out->steps[j] = out->steps[j - 1];
            --j;
        }
        out->steps[j] = key;
    }

    for (size_t i = 0; i < out->count; ++i) {
        out->steps[i].order = (int)(i + 1);
    }
    wt_doctor_assign_depends(out);
    wt_doctor_pick_next(out);
    return WT_OK;
}

static void wt_doctor_print_step_text(FILE *out, const WT_DoctorPlanStep *s)
{
    fprintf(out, "%d. [%s] %s - %s\n", s->order, s->rec_id, s->title,
            s->applyable ? "APPLY" : "REVIEW");
    fprintf(out, "   Group: %s\n", wt_doctor_group_name(s->group));
    fprintf(out, "   Severity: %s  Risk: %s  Confidence: %d%%\n",
            wt_doctor_severity_name(s->severity),
            wt_doctor_risk_name(s->risk), s->confidence_percent);
    if (s->confidence_basis[0] != '\0') {
        fprintf(out, "   Confidence basis: %s\n", s->confidence_basis);
    }
    if (s->depends_on[0] != '\0') {
        fprintf(out, "   After: %s\n", s->depends_on);
    }
    fprintf(out, "   Command: %s\n", s->command);
    if (s->applyable) {
        fprintf(out, "   Preview: %s --dry-run\n", s->command);
    }
    fprintf(out, "   Note: %s\n\n", s->note);
}

void wt_doctor_plan_print_text(FILE *out, const WT_DoctorPlan *plan)
{
    static const WT_DoctorGroup k_groups[] = {
        WT_DOCTOR_GROUP_MEASURED,
        WT_DOCTOR_GROUP_ADVISORY,
        WT_DOCTOR_GROUP_APPLYABLE,
    };
    static const char *k_headers[] = {
        "Measured findings",
        "Advisory",
        "Applyable with confirmation",
    };

    if (out == NULL || plan == NULL) {
        return;
    }

    fputs("\nGuided Doctor Plan\n", out);
    fputs("------------------\n", out);
    fprintf(out,
            "%zu step(s): %zu measured, %zu advisory, %zu applyable with "
            "confirmation.\n"
            "WinTune never applies the whole plan in one shot - confirm each "
            "mutating step (or use --dry-run to preview).\n\n",
            plan->count, plan->measured_count, plan->advisory_count,
            plan->applyable_count);

    if (plan->count == 0) {
        fputs("No steps. Nothing needs attention based on the current samples.\n",
              out);
    } else {
        for (size_t g = 0; g < sizeof(k_groups) / sizeof(k_groups[0]); ++g) {
            size_t shown = 0;
            for (size_t i = 0; i < plan->count; ++i) {
                if (plan->steps[i].group == k_groups[g]) {
                    if (shown == 0) {
                        fprintf(out, "%s\n", k_headers[g]);
                        fputs("----------------------------\n", out);
                    }
                    wt_doctor_print_step_text(out, &plan->steps[i]);
                    shown++;
                }
            }
        }
    }

    /* Phase 77: single next command at the end of doctor. */
    fputs("Next command\n", out);
    fputs("------------\n", out);
    if (plan->next_command[0] != '\0') {
        fprintf(out, "%s\n", plan->next_command);
        if (plan->next_rec_id[0] != '\0') {
            fprintf(out, "(%s%s)\n", plan->next_rec_id,
                    plan->next_applyable ? "; confirm or use --dry-run" : "");
        }
    } else {
        fputs("none\n", out);
    }
}

static void wt_json_esc(FILE *out, const char *s)
{
    if (s == NULL) {
        return;
    }
    for (const char *p = s; *p != '\0'; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            fputc('\\', out);
            fputc((char)c, out);
        } else if (c < 0x20) {
            fprintf(out, "\\u%04x", c);
        } else {
            fputc((char)c, out);
        }
    }
}

void wt_doctor_plan_print_json(FILE *out, const WT_DoctorPlan *plan)
{
    if (out == NULL || plan == NULL) {
        return;
    }
    fputs("{\n", out);
    fputs("  \"command\": \"doctor\",\n", out);
    fputs("  \"guided_plan\": {\n", out);
    fprintf(out, "    \"step_count\": %zu,\n", plan->count);
    fprintf(out, "    \"measured_count\": %zu,\n", plan->measured_count);
    fprintf(out, "    \"advisory_count\": %zu,\n", plan->advisory_count);
    fprintf(out, "    \"applyable_count\": %zu,\n", plan->applyable_count);
    fprintf(out, "    \"review_count\": %zu,\n", plan->review_count);
    fputs("    \"next_command\": ", out);
    if (plan->next_command[0] != '\0') {
        fputc('"', out);
        wt_json_esc(out, plan->next_command);
        fputc('"', out);
    } else {
        fputs("null", out);
    }
    fputs(",\n", out);
    fputs("    \"next_rec_id\": ", out);
    if (plan->next_rec_id[0] != '\0') {
        fputc('"', out);
        wt_json_esc(out, plan->next_rec_id);
        fputc('"', out);
    } else {
        fputs("null", out);
    }
    fputs(",\n", out);
    fprintf(out, "    \"next_applyable\": %s,\n",
            plan->next_applyable ? "true" : "false");
    fputs("    \"note\": \"Confirm each apply separately. Never fix-everything "
          "with a single --yes.\",\n",
          out);
    fputs("    \"steps\": [\n", out);
    for (size_t i = 0; i < plan->count; ++i) {
        const WT_DoctorPlanStep *s = &plan->steps[i];
        fputs("      {\n", out);
        fprintf(out, "        \"order\": %d,\n", s->order);
        fputs("        \"id\": \"", out);
        wt_json_esc(out, s->rec_id);
        fputs("\",\n", out);
        fputs("        \"title\": \"", out);
        wt_json_esc(out, s->title);
        fputs("\",\n", out);
        fputs("        \"command\": \"", out);
        wt_json_esc(out, s->command);
        fputs("\",\n", out);
        fputs("        \"depends_on\": ", out);
        if (s->depends_on[0] != '\0') {
            fputc('"', out);
            wt_json_esc(out, s->depends_on);
            fputc('"', out);
        } else {
            fputs("null", out);
        }
        fputs(",\n", out);
        fprintf(out, "        \"severity\": \"%s\",\n",
                wt_doctor_severity_name(s->severity));
        fprintf(out, "        \"risk\": \"%s\",\n",
                wt_doctor_risk_name(s->risk));
        fprintf(out, "        \"requires_admin\": %s,\n",
                s->requires_admin ? "true" : "false");
        fprintf(out, "        \"rollback_available\": %s,\n",
                s->rollback_available ? "true" : "false");
        fprintf(out, "        \"confidence_percent\": %d,\n",
                s->confidence_percent);
        fputs("        \"confidence_basis\": ", out);
        if (s->confidence_basis[0] != '\0') {
            fputc('"', out);
            wt_json_esc(out, s->confidence_basis);
            fputc('"', out);
        } else {
            fputs("null", out);
        }
        fputs(",\n", out);
        fprintf(out, "        \"group\": \"%s\",\n",
                wt_doctor_group_name(s->group));
        fprintf(out, "        \"applyable\": %s,\n",
                s->applyable ? "true" : "false");
        fprintf(out, "        \"confirm_required\": %s,\n",
                s->applyable ? "true" : "false");
        fputs("        \"note\": \"", out);
        wt_json_esc(out, s->note);
        fputs("\"\n", out);
        fputs(i + 1 < plan->count ? "      },\n" : "      }\n", out);
    }
    fputs("    ]\n", out);
    fputs("  }\n", out);
    fputs("}\n", out);
}

const WT_DoctorPlanStep *wt_doctor_plan_next_reversible(const WT_DoctorPlan *plan)
{
    if (plan == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < plan->count; ++i) {
        const WT_DoctorPlanStep *s = &plan->steps[i];
        if (s->applyable && s->rollback_available && s->command[0] != '\0') {
            return s;
        }
    }
    return NULL;
}

WT_Result wt_doctor_parse_apply_action(const char *action,
                                       char *rec_id, size_t rec_id_cap,
                                       char *target_id, size_t target_cap,
                                       unsigned long *delay_seconds)
{
    const char *p;
    size_t n;

    if (rec_id != NULL && rec_id_cap > 0) {
        rec_id[0] = '\0';
    }
    if (target_id != NULL && target_cap > 0) {
        target_id[0] = '\0';
    }
    if (delay_seconds != NULL) {
        *delay_seconds = 0;
    }
    if (action == NULL || rec_id == NULL || rec_id_cap == 0) {
        return WT_ERR_INVALID_ARGUMENT;
    }

    p = action;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (strncmp(p, "wintune apply ", 14) != 0) {
        return WT_ERR_NOT_SUPPORTED;
    }
    p += 14;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0') {
        return WT_ERR_INVALID_ARGUMENT;
    }

    n = 0;
    while (p[n] != '\0' && p[n] != ' ' && p[n] != '\t') {
        ++n;
    }
    if (n + 1 > rec_id_cap) {
        return WT_ERR_INVALID_ARGUMENT;
    }
    memcpy(rec_id, p, n);
    rec_id[n] = '\0';
    p += n;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }

    if (*p == '"') {
        const char *end;
        ++p;
        end = strchr(p, '"');
        if (end == NULL) {
            return WT_ERR_INVALID_ARGUMENT;
        }
        n = (size_t)(end - p);
        if (target_id != NULL && target_cap > 0) {
            if (n + 1 > target_cap) {
                return WT_ERR_INVALID_ARGUMENT;
            }
            memcpy(target_id, p, n);
            target_id[n] = '\0';
        }
        p = end + 1;
    } else if (*p != '\0' && strncmp(p, "--", 2) != 0) {
        n = 0;
        while (p[n] != '\0' && p[n] != ' ' && p[n] != '\t') {
            ++n;
        }
        if (target_id != NULL && target_cap > 0) {
            if (n + 1 > target_cap) {
                return WT_ERR_INVALID_ARGUMENT;
            }
            memcpy(target_id, p, n);
            target_id[n] = '\0';
        }
        p += n;
    }

    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (strncmp(p, "--seconds", 9) == 0) {
        p += 9;
        while (*p == ' ' || *p == '\t') {
            ++p;
        }
        if (*p == '\0') {
            return WT_ERR_INVALID_ARGUMENT;
        }
        if (delay_seconds != NULL) {
            *delay_seconds = strtoul(p, NULL, 10);
        }
    }
    return WT_OK;
}
