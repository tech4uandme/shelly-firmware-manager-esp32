#pragma once

#include <vector>

#include "update_job.h"

namespace sfm {

class UpdateJobStore {
 public:
  bool load(std::vector<UpdateJob>& jobs, uint32_t& nextId);
  bool save(const std::vector<UpdateJob>& jobs, uint32_t nextId);

 private:
   bool resetRejectedHistory(std::vector<UpdateJob>& jobs, uint32_t& nextId,
                             const char* reason);
   bool mounted_ = false;
};

}  // namespace sfm
