#ifndef WINTUNE_DOCTOR_PLAN_H
#define WINTUNE_DOCTOR_PLAN_H

#include <stddef.h>
#include <stdio.h>

#include "common/error.h"
#include "core/recommendations.h"

#define WT_MAX_DOCTOR_STEPS WT_MAX_RECOMMENDATIONS

/* Phase 76: how a doctor step is presented. Applyable wins over measured. */
typedef enum WT_DoctorGroup {
    WT_DOCTOR_GROUP_MEASURED = 0, /* sample / sensor / boot measurement */
    WT_DOCTOR_GROUP_ADVISORY,     /* review-only state (updates, blockers, …) */
    WT_DOCTOR_GROUP_APPLYABLE     /* confirmed apply path exists */
} WT_DoctorGroup;

typedef struct WT_DoctorPlanStep {
    int order; /* 1-based sequence */
    char rec_id[64];
    char title[128];
    char command[256];
    char depends_on[64]; /* prior step rec_id, or empty */
    char note[192];
    WT_Severity severity;
    WT_Risk risk;
    int requires_admin;
    int rollback_available;
    int confidence_percent;
    char confidence_basis[96]; /* Phase 75: same basis as the recommendation */
    int applyable; /* 1 = safe apply path exists; still needs confirm */
    WT_DoctorGroup group; /* Phase 76 */
} WT_DoctorPlanStep;

typedef struct WT_DoctorPlan {
    WT_DoctorPlanStep steps[WT_MAX_DOCTOR_STEPS];
    size_t count;
    size_t measured_count;
    size_t advisory_count;
    size_t applyable_count;
    size_t review_count; /* measured + advisory (non-applyable) */
    /* Phase 77: single suggested next command (empty when none). */
    char next_command[256];
    char next_rec_id[64];
    int next_applyable;
} WT_DoctorPlan;

void wt_doctor_plan_init(WT_DoctorPlan *plan);

/* Builds an ordered checklist from recommendations. Read-only; never applies. */
WT_Result wt_doctor_plan_build(const WT_RecommendationList *recs,
                               WT_DoctorPlan *out);

void wt_doctor_plan_print_text(FILE *out, const WT_DoctorPlan *plan);
void wt_doctor_plan_print_json(FILE *out, const WT_DoctorPlan *plan);

/* True when the recommendation has a confirmed-apply path (not advisory-only). */
int wt_doctor_step_is_applyable(const WT_Recommendation *rec);

/* Phase 76: measured / advisory / applyable classification. */
WT_DoctorGroup wt_doctor_step_group(const WT_Recommendation *rec);
const char *wt_doctor_group_name(WT_DoctorGroup group);

/* Phase 87: first applyable step that records rollback (NULL if none). */
const WT_DoctorPlanStep *wt_doctor_plan_next_reversible(const WT_DoctorPlan *plan);

/* Parse a generated "wintune apply …" action into apply arguments.
 * Returns WT_OK when rec_id is filled; target/delay may be empty/0. */
WT_Result wt_doctor_parse_apply_action(const char *action,
                                       char *rec_id, size_t rec_id_cap,
                                       char *target_id, size_t target_cap,
                                       unsigned long *delay_seconds);

#endif /* WINTUNE_DOCTOR_PLAN_H */
