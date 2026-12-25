#include "coredcc/scene/instance_buffers.h"

#include "coredcc/api/context.h"

#include <utility>

namespace coredcc {

namespace {

bool isZero(const Hash128 &key)
{
  return key.lo == 0 && key.hi == 0;
}

/* Whether `material` is -1 or in a table of `size`. */
bool isMaterial(int32_t material, size_t size)
{
  return material == -1 || (material >= 0 && size_t(material) < size);
}

/* `of` says which one, if there can be several. */
std::string materialProblem(int32_t material, size_t size, const std::string &of = "")
{
  return "has the material " + std::to_string(material) + of + ", with " +
         std::to_string(size) + " materials";
}

Status instancesError(StatusCode code, const std::string &what)
{
  return Status::error(code, ("InstanceBuffers: " + what).c_str());
}

} // namespace

void InstanceBuffers::clear()
{
  /* The list's own arrays keep their memory for the next list. */
  list_.origin = double3(0.0, 0.0, 0.0);
  list_.prototypes.clear();
  list_.materials.clear();
  list_.transforms.clear();
  list_.prototype.clear();
  list_.keys.clear();
  list_.material.clear();
  places_.clear();
}

Status InstanceBuffers::fail(Status status, double version)
{
  /* A renderer has something to drop only if there was something. */
  changed_ = changed_ || valid_;
  clear();
  valid_ = false;
  version_ = 0.0;
  failedVersion_ = version;
  error_ = status;
  return status;
}

Status InstanceBuffers::update(Context &ctx, BlockHandle block)
{
  Runtime &rt = ctx.runtime();
  if (rt.hasStickyError()) {
    return instancesError(StatusCode::FailedPrecondition,
                          "a sticky error is pending; take it first");
  }
  const Library *lib = ctx.library();
  const RenderInstances source =
      lib ? lib->query<RenderInstances>(block) : RenderInstances();
  const bool same = lib == library_ && block == block_ && source.table() == table_;
  library_ = lib;
  block_ = block;
  table_ = source.table();
  if (!source) {
    return fail(instancesError(StatusCode::NotFound, "the block has no render instances"),
                0.0);
  }
  const Result<double> asked = detail::askVersion(
      rt, "InstanceBuffers: ", [&source] { return source.instancesVersion(); });
  if (!asked.ok()) {
    return fail(asked.status(), 0.0);
  }
  const double version = *asked;
  if (same && valid_ && version == version_) {
    return Status();
  }
  if (same && !valid_ && failedVersion_ != 0.0 && version == failedVersion_) {
    return error_;
  }

  clear();
  Status status = source.readInstances(list_);
  if (rt.hasStickyError()) {
    status = rt.takeStickyError();
  }
  if (status.ok()) {
    if (const std::string wrong = problem(); !wrong.empty()) {
      status = instancesError(StatusCode::InvalidArgument, wrong);
    }
  }
  if (!status.ok()) {
    return fail(std::move(status), version);
  }
  valid_ = true;
  changed_ = true;
  version_ = version;
  failedVersion_ = 0.0;
  error_ = Status();
  return Status();
}

std::string InstanceBuffers::problem()
{
  const size_t count = list_.count();
  if (count > kInstancesMax) {
    return std::to_string(count) + " instances, more than a block may give";
  }
  if (list_.transforms.size() != count * 12 || list_.keys.size() != count ||
      (list_.material.size() != 0 && list_.material.size() != count))
  {
    return "arrays of different lengths: " + std::to_string(count) + " prototypes, " +
           std::to_string(list_.transforms.size()) + " numbers of transforms, " +
           std::to_string(list_.keys.size()) + " keys and " +
           std::to_string(list_.material.size()) + " materials of instances";
  }
  for (int i = 0; i < 3; i++) {
    if (!bvh::finite(list_.origin[i])) {
      return "an origin that isn't finite";
    }
  }
  const size_t materials = list_.materials.size();
  for (size_t i = 0; i < list_.prototypes.size(); i++) {
    const InstancePrototype &p = list_.prototypes[int(i)];
    const std::string who = "prototype " + std::to_string(i) + " ";
    if (isZero(p.key)) {
      return who + "has the key 0";
    }
    if (!p.bounds.allFinite()) {
      return who + "has bounds that aren't finite";
    }
    for (size_t number = 0; number < p.materials.size(); number++) {
      const int32_t material = p.materials[int(number)];
      if (!isMaterial(material, materials)) {
        const std::string of = " for the number " + std::to_string(number);
        return who + materialProblem(material, materials, of);
      }
    }
  }

  const float *m = list_.transforms.data();
  const uint32_t *prototype = list_.prototype.data();
  const Hash128 *keys = list_.keys.data();
  const int32_t *material = list_.material.size() != 0 ? list_.material.data() : nullptr;
  const auto instance = [](size_t place) {
    return "the instance at " + std::to_string(place) + " ";
  };
  places_.reserve(count);
  for (size_t i = 0; i < count; i++, m += 12) {
    if (prototype[i] >= list_.prototypes.size()) {
      return instance(i) + "has the prototype " + std::to_string(prototype[i]) +
             ", with " + std::to_string(list_.prototypes.size()) + " prototypes";
    }
    if (material && !isMaterial(material[i], materials)) {
      return instance(i) + materialProblem(material[i], materials);
    }
    bool finite = true;
    for (int k = 0; k < 12; k++) {
      finite = finite && bvh::finite(m[k]);
    }
    if (!finite) {
      return instance(i) + "has a transform that isn't finite";
    }
    if (isZero(keys[i])) {
      return instance(i) + "has the key 0";
    }
    const PlaceKey key{keys[i]};
    const int32_t place = int32_t(i);
    if (!places_.add(key, place)) {
      return instance(i) + "has the key of the one at " +
             std::to_string(*places_.lookup_ptr(key));
    }
  }
  return std::string();
}

int32_t InstanceBuffers::find(const Hash128 &key) const
{
  const int32_t *place = places_.lookup_ptr(PlaceKey{key});
  return place ? *place : -1;
}

} // namespace coredcc
