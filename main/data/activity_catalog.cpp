#include "data/activity_catalog.h"

#include <iterator>

namespace spark::data {
namespace {

#include "data/activity_catalog_generated.inc"

}  // namespace

const SubjectDefinition* subjects()
{
    return kSubjects;
}

std::size_t subject_count()
{
    return std::size(kSubjects);
}

const SubjectDefinition& subject_at(std::size_t subject_index)
{
    return kSubjects[subject_index % subject_count()];
}

const ActivityDefinition& activity_at(
    std::size_t subject_index,
    std::size_t activity_index)
{
    const auto& subject = subject_at(subject_index);
    return subject.activities[activity_index % subject.activity_count];
}

}  // namespace spark::data
