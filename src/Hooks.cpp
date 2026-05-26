#include "Hooks.h"
#include "Manager.h"

#include "EditorIDMapper/EditorIDMapperAPI.h"
#include <NiGeometry.h>
#include <regex>

namespace ObjectPlacer
{
	bool g_hooksInstalled = false;
	std::unordered_set<NiTriShape*> shapes;
	static std::unordered_set<UInt32> g_processedRefs;
	static std::unordered_set<UInt32> g_lightRefs;

	typedef TESObjectREFR* (__cdecl* _PlaceObjectRef)(
		TESForm* baseForm,
		float* pos,
		float* rot,
		TESObjectCELL* cell,
		TESWorldSpace* worldSpace,
		TESObjectREFR* existingRefr
		);

	static _PlaceObjectRef PlaceObjectRef =
		(_PlaceObjectRef)0x0044A7D0;

	TESObjectREFR* SpawnObjectAtPos(TESObjectREFR* sourceRef,
		TESForm* baseForm,
		NiVector3 worldPos)
	{
		if (!sourceRef || !baseForm)
			return nullptr;

		TESObjectREFR* newRef = sourceRef->Create(true);

		float pos[3] =
		{
			worldPos.x,
			worldPos.y,
			worldPos.z
		};

		float rot[3] =
		{
			sourceRef->rotX,
			sourceRef->rotY,
			sourceRef->rotZ
		};

		TESObjectCELL* cell = sourceRef->parentCell;

		if (newRef)
		{
			// 1. Assign identity
			newRef->baseForm = baseForm;

			// 2. Set coordinates
			newRef->posX = pos[0];
			newRef->posY = pos[1];
			newRef->posZ = pos[2];

			// 3. Set orientation
			newRef->rotX = rot[0];
			newRef->rotY = rot[1];
			newRef->rotZ = rot[2];

			// 4. Link to world (Critical Step)
			// If you don't assign it to a cell, the engine's update loop will ignore it
			newRef->parentCell = cell;

			// 5. Activate it
			// This tells the engine to register the reference and build its 3D model
			//newRef->flags |= TESForm::kFormFlags_Active;
			newRef->Update3D();
			newRef->UpdateLights();
			newRef->UpdateNiNode();
			_MESSAGE("Spawned light");
		}

		return newRef;
	}

	TESObjectREFR* SpawnObjectAtNode(
		TESObjectREFR* sourceRef,
		TESForm* baseForm,
		NiAVObject* node)
	{
		if (!sourceRef || !baseForm || !node)
			return nullptr;

		NiVector3 worldPos = node->m_worldTranslate;

		float pos[3] =
		{
			worldPos.x,
			worldPos.y,
			worldPos.z
		};

		float rot[3] =
		{
			sourceRef->rotX,
			sourceRef->rotY,
			sourceRef->rotZ
		};

		TESObjectCELL* cell = sourceRef->parentCell;

		TESWorldSpace* world = nullptr;

		// exterior cells use worldspaces
		if (cell && !cell->IsInterior())
		{
			world = cell->worldSpace;
		}

		TESObjectREFR* newRef =  sourceRef->Create(true);

		if (newRef)
		{
			// 1. Assign identity
			newRef->baseForm = baseForm;

			// 2. Set coordinates
			newRef->posX = pos[0];
			newRef->posY = pos[1];
			newRef->posZ = pos[2];

			// 3. Set orientation
			newRef->rotX = rot[0];
			newRef->rotY = rot[1];
			newRef->rotZ = rot[2];

			// 4. Link to world (Critical Step)
			// If you don't assign it to a cell, the engine's update loop will ignore it
			newRef->parentCell = cell;

			// 5. Activate it
			// This tells the engine to register the reference and build its 3D model
			//newRef->flags |= TESForm::kFormFlags_Active;
			newRef->Update3D();
			newRef->UpdateLights();
			newRef->UpdateNiNode();
		}

		return newRef;
	}

	bool IsWindowTexture(const char* fileName)
	{
		// Search for the pattern anywhere in the string
		std::regex pattern("window.*L\\.dds$", std::regex_constants::icase);

		return std::regex_search(fileName, pattern);
	}

	bool ShapeUsesTexture(NiTriShape* shape, const char* match)
	{
		if (!shape || !match)
			return false;

		for (auto node = shape->m_propertyList.start;
			node;
			node = node->next)
		{
			NiProperty* prop = node->data;
			if (!prop)
				continue;

			NiRTTI* rtti = prop->GetType();
			if (!rtti || !rtti->name)
				continue;

			if (strcmp(rtti->name, "BSShaderPPLightingProperty") == 0)
			{
				BSShaderPPLightingProperty* shader = (BSShaderPPLightingProperty*)prop;
				if (shader && shader->diffuse)
				{
					NiSourceTexture* tex = (NiSourceTexture*)shader->diffuse[0];

					if (tex && tex->fileName)
					{
						if (IsWindowTexture(tex->fileName))
						{
							return true;
						}
					}
				}
			}
			else if (strcmp(rtti->name, "NiTexturingProperty") == 0)
			{
				NiTexturingProperty* tex = (NiTexturingProperty*)prop;

				NiTArray<NiTexturingProperty::Map*>& maps = tex->m_maps;

				for (UInt32 i = 0; i < maps.numObjs; i++)
				{
					NiTexturingProperty::Map* map = maps.data[i];
					if (!map || !map->m_spTexture)
						continue;

					NiSourceTexture* texObj =
						(NiSourceTexture*)map->m_spTexture;

					if (!texObj || !texObj->m_pcName)
						continue;

					if (strstr(texObj->m_pcName, match))
						return true;
				}
			}
		}

		return false;
	}

	NiTriShape* CheckNodes(NiAVObject* obj, const char* match)
	{
		if (!obj)
			return nullptr;

		NiRTTI* rtti = obj->GetType();

		if (!rtti || !rtti->name)
			return nullptr;

		// ---- Shape ----
		if (strcmp(rtti->name, "NiTriShape") == 0)
		{
			NiTriShape* shape = (NiTriShape*)obj;
			if (ShapeUsesTexture(shape, match))
			{
				shapes.emplace(shape);
				return shape;
			}
		}

		// ---- Node ----
		else if (strcmp(rtti->name, "NiNode") == 0)
		{
			NiNode* node = (NiNode*)obj;

			NiTArray<NiAVObject*>& children = node->m_children;

			for (UInt32 i = 0; i < children.numObjs; i++)
			{
				NiTriShape* found =
					CheckNodes(children.data[i], match);

				if (found)
					return found;
			}
		}

		else if (strcmp(rtti->name, "BSFadeNode") == 0)
		{
			BSFadeNode* node = (BSFadeNode*)obj;

			NiTArray<NiAVObject*>& children = node->m_children;

			for (UInt32 i = 0; i < children.numObjs; i++)
			{
				NiTriShape* found =
					CheckNodes(children.data[i], match);

				if (found)
					return found;
			}
		}

		return nullptr;
	}

	void BuildRotMatrix(float rx, float ry, float rz, NiMatrix33& m)
	{
		float cx = cosf(rx), sx = sinf(rx);
		float cy = cosf(ry), sy = sinf(ry);
		float cz = cosf(rz), sz = sinf(rz);

		// ZYX rotation (standard game convention)
		float m11 = cy * cz;
		float m12 = sx * sy * cz - cx * sz;
		float m13 = cx * sy * cz + sx * sz;

		float m21 = cy * sz;
		float m22 = sx * sy * sz + cx * cz;
		float m23 = cx * sy * sz - sx * cz;

		float m31 = -sy;
		float m32 = sx * cy;
		float m33 = cx * cy;

		m.data[0] = m11; m.data[1] = m12; m.data[2] = m13;
		m.data[3] = m21; m.data[4] = m22; m.data[5] = m23;
		m.data[6] = m31; m.data[7] = m32; m.data[8] = m33;
	}

	NiPoint3 Rotate(const NiMatrix33& m, const NiVector3& v)
	{
		return NiPoint3(
			m.data[0] * v.x + m.data[1] * v.y + m.data[2] * v.z,
			m.data[3] * v.x + m.data[4] * v.y + m.data[5] * v.z,
			m.data[6] * v.x + m.data[7] * v.y + m.data[8] * v.z
		);
	}

	NiPoint3 Mul(const NiMatrix33& m, const NiVector3& v)
	{
		return NiPoint3(
			m.data[0] * v.x + m.data[1] * v.y + m.data[2] * v.z,
			m.data[3] * v.x + m.data[4] * v.y + m.data[5] * v.z,
			m.data[6] * v.x + m.data[7] * v.y + m.data[8] * v.z
		);
	}

	inline NiPoint3 TransformPoint(const NiAVObject* obj, const NiPoint3& local)
	{
		float sx = local.x * obj->m_worldScale;
		float sy = local.y * obj->m_worldScale;
		float sz = local.z * obj->m_worldScale;

		const float* m = obj->m_worldRotate.data;

		return {
			m[0] * sx + m[1] * sy + m[2] * sz + obj->m_worldTranslate.x,
			m[3] * sx + m[4] * sy + m[5] * sz + obj->m_worldTranslate.y,
			m[6] * sx + m[7] * sy + m[8] * sz + obj->m_worldTranslate.z
		};
	}

	// Minimal Union-Find
	struct UF
	{
		std::vector<int> p;
		UF(int n) : p(n) { std::iota(p.begin(), p.end(), 0); }
		int find(int x) { return p[x] == x ? x : p[x] = find(p[x]); }
		void unite(int a, int b) { p[find(a)] = find(b); }
	};

	std::vector<NiPoint3> GetWorldVertices(NiTriShape* shape)
	{
		auto* data = static_cast<NiGeometryData*>(shape->geomData);
		if (!data || !data->m_pkVertex || data->m_usVertices == 0)
			return {};

		auto* verts = static_cast<NiPoint3*>(data->m_pkVertex);

		std::vector<NiPoint3> out;
		out.reserve(data->m_usVertices);
		for (UInt16 i = 0; i < data->m_usVertices; ++i)
			out.push_back(TransformPoint(shape, verts[i]));

		return out;
	}

	inline float DistSq(const NiPoint3& a, const NiPoint3& b)
	{
		float dx = a.x - b.x;
		float dy = a.y - b.y;
		float dz = a.z - b.z;
		return (dx * dx) + (dy * dy) + (dz * dz);
	}

	// Returns the actual distance
	inline float Dist(const NiPoint3& a, const NiPoint3& b)
	{
		return sqrtf(DistSq(a, b));
	}

	NiPoint3 CalculateNormal(NiPoint3 a, NiPoint3 b, NiPoint3 c)
	{
		NiPoint3 v1 = b - a;
		NiPoint3 v2 = c - a;
		// Cross product
		NiPoint3 res;
		res.x = v1.y * v2.z - v1.z * v2.y;
		res.y = v1.z * v2.x - v1.x * v2.z;
		res.z = v1.x * v2.y - v1.y * v2.x;
		// Normalize (Optional but recommended)
		return res;
	}

	NiPoint3 GetWorldCenter(NiTriShape* shape, NiPoint3 localCenter)
	{
		// Access the members directly from the shape's world transform fields
		float* rot = (float*)&shape->m_worldRotate; // Treat the matrix as a float array
		NiVector3& trans = shape->m_worldTranslate;
		float scale = shape->m_worldScale;

		// Perform Matrix * Vector * Scale + Translation
		NiPoint3 worldCenter;

		// Matrix is 3x3 (row-major: index 0,1,2 = row 0, etc.)
		worldCenter.x = ((rot[0] * localCenter.x + rot[1] * localCenter.y + rot[2] * localCenter.z) * scale) + trans.x;
		worldCenter.y = ((rot[3] * localCenter.x + rot[4] * localCenter.y + rot[5] * localCenter.z) * scale) + trans.y;
		worldCenter.z = ((rot[6] * localCenter.x + rot[7] * localCenter.y + rot[8] * localCenter.z) * scale) + trans.z;

		return worldCenter;
	}

	std::vector<NiPoint3> DeDuplicateCentroids(std::vector<NiPoint3>& rawCentroids, float minDistance = 15.0f)
	{
		std::vector<NiPoint3> unique;
		for (const auto& p : rawCentroids)
		{
			bool tooClose = false;
			for (const auto& u : unique)
			{
				if (DistSq(p, u) < (minDistance * minDistance))
				{
					tooClose = true;
					break;
				}
			}
			if (!tooClose) unique.push_back(p);
		}
		return unique;
	}

	std::vector<NiPoint3> GetWindowCentroids(NiTriShape* shape)
	{
		NiTriShapeData* data = (NiTriShapeData*)shape->geomData;
		NiPoint3* verts = (NiPoint3*)data->m_pkVertex;
		UInt16* tris = data->m_pusTriList;

		std::vector<NiPoint3> results;
		for (int t = 0; t < data->GetNumTris(); t += 2)
		{
			// 1. Get the 4 vertices (this assumes a standard quad-mesh window)
			NiPoint3 v[4] = { verts[tris[t * 3 + 0]], verts[tris[t * 3 + 1]], verts[tris[t * 3 + 2]], verts[tris[(t + 1) * 3 + 2]] };

			// 2. Geometry Constraint: Aspect Ratio
			// Window panes are roughly square; slats are long and thin.
			float width = Dist(v[0], v[1]);
			float height = Dist(v[1], v[2]);
			float ratio = (width > height) ? (width / height) : (height / width);

			// If the ratio is > 3.0, it's likely a slat or frame component
			//if (ratio > 3.0f) continue;

			// 3. Geometry Constraint: Normal Alignment
			// Calculate the normal of the quad to ensure it faces 'outward'
			NiPoint3 normal = CalculateNormal(v[0], v[1], v[2]);

			// If the normal is pointing 'up' or 'down' (e.g., Z > 0.9), it's a floor/roof ledge
			//if (abs(normal.z) > 0.9f) continue;

			// 4. Calculate centroid and transform to world space
			NiPoint3 localCenter = (v[0] + v[1] + v[2] + v[3]) * 0.25f;
			results.push_back(GetWorldCenter(shape, localCenter));
		}
		return results;
	}
	
	// Helper to use as key in unordered_map
	struct GridKey
	{
		int x, y, z;
		bool operator==(const GridKey& o) const { return x == o.x && y == o.y && z == o.z; }
	};

	// Custom hasher for GridKey
	struct GridHasher
	{
		size_t operator()(const GridKey& k) const
		{
			return ((k.x * 73856093) ^ (k.y * 19349663) ^ (k.z * 83492791));
		}
	};

	struct Cluster
	{
		NiPoint3 sumPos = { 0,0,0 };
		NiPoint3 sumNormal = { 0,0,0 };
		int count = 0;
	};

	// Group centroids by their surface normal (the direction they face)
	struct FacadeKey
	{
		int nx, ny, nz; // Rounded normal components
		bool operator==(const FacadeKey& o) const { return nx == o.nx && ny == o.ny && nz == o.nz; }
	};

	struct FacadeHasher
	{
		size_t operator()(const FacadeKey& k) const
		{
			return (k.nx * 100) ^ (k.ny * 1000) ^ (k.nz * 10000);
		}
	};

	struct WindowCluster
	{
		NiPoint3 position;
		NiPoint3 normal;
	};

	NiPoint3 GetFacadeNormal(const Cluster& c)
	{
		NiPoint3 n;
		n.x = c.sumNormal.x / c.count;
		n.y = c.sumNormal.y / c.count;
		n.z = c.sumNormal.z / c.count;

		// Normalize the result to get a unit vector
		float mag = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
		if (mag > 0.0001f)
		{
			n.x /= mag; n.y /= mag; n.z /= mag;
		}
		return n;
	}

	std::vector<WindowCluster> GetWindowCentroids2(NiTriShape* shape, float cellSize = 10.0f)
	{
		NiTriShapeData* data = (NiTriShapeData*)shape->geomData;
		NiPoint3* verts = (NiPoint3*)data->m_pkVertex;
		UInt16* tris = data->m_pusTriList;

		std::unordered_map<GridKey, Cluster, GridHasher> buckets;

		for (int t = 0; t < data->GetNumTris(); t++)
		{
			NiPoint3 v[3] = { verts[tris[t * 3 + 0]], verts[tris[t * 3 + 1]], verts[tris[t * 3 + 2]] };
			NiPoint3 localCenter = (v[0] + v[1] + v[2]) * (1.0f / 3.0f);
			NiPoint3 worldPos = GetWorldCenter(shape, localCenter);

			// --- ADD THIS: Calculate Normal ---
			NiPoint3 triNormal = CalculateNormal(v[0], v[1], v[2]);
			// ----------------------------------

			GridKey key = { (int)(worldPos.x / cellSize), (int)(worldPos.y / cellSize), (int)(worldPos.z / cellSize) };

			auto& c = buckets[key];
			c.sumPos.x += worldPos.x;
			c.sumPos.y += worldPos.y;
			c.sumPos.z += worldPos.z;

			// --- ADD THIS: Accumulate Normal ---
			c.sumNormal.x += triNormal.x;
			c.sumNormal.y += triNormal.y;
			c.sumNormal.z += triNormal.z;
			// -----------------------------------

			c.count++;
		}

		// 4. Finalize centroids
		std::vector<WindowCluster> results;
		for (auto const& [key, c] : buckets)
		{
			if (c.count > 0)
			{
				NiPoint3 pos = { c.sumPos.x / c.count, c.sumPos.y / c.count, c.sumPos.z / c.count };

				// Normalize the accumulated normal
				NiPoint3 norm = { c.sumNormal.x / c.count, c.sumNormal.y / c.count, c.sumNormal.z / c.count };
				float mag = sqrtf(norm.x * norm.x + norm.y * norm.y + norm.z * norm.z);
				if (mag > 0.0001f) { norm.x /= mag; norm.y /= mag; norm.z /= mag; }

				results.push_back({ pos, norm });
			}
		}
		return results;
	}

	void GroupAndSpawnLights(TESObjectREFR* ref, TESForm* form, NiTriShape* shape)
	{
		auto windowClusters = GetWindowCentroids2(shape);
		std::unordered_map<FacadeKey, NiPoint3, FacadeHasher> facades;
		std::unordered_map<FacadeKey, int, FacadeHasher> counts;

		for (auto& cluster : windowClusters)
		{
			// Use the normal we already calculated!
			NiPoint3 n = cluster.normal;
			FacadeKey key = { (int)(n.x * 5), (int)(n.y * 5), (int)(n.z * 5) };

			// Aggregate positions
			facades[key].x += cluster.position.x;
			facades[key].y += cluster.position.y;
			facades[key].z += cluster.position.z;
			counts[key]++;
		}

		// Spawn one light per building side
		for (auto const& [key, sum] : facades)
		{
			int count = counts[key];
			NiVector3 avgPos = { sum.x / count, sum.y / count, sum.z / count };
			SpawnObjectAtPos(ref, form, avgPos);
		}
	}


	// Returns one centroid per connected window cluster.
	// proximitySq: vertices closer than this (Oblivion units²) are pre-merged.
	std::vector<NiPoint3> ClusterWindowCentroids(
		NiTriShape* shape,
		float proximitySq = 4.0f)   // ~2 unit radius – tune per mesh scale
	{
		auto worldVerts = GetWorldVertices(shape);
		if (worldVerts.empty()) return {};

		int N = (int)worldVerts.size();
		UF uf(N);

		// (a) proximity pass – weld vertices that are nearly co-located
		//     O(N²) is fine for typical window meshes (< a few hundred verts)
		for (int i = 0; i < N; ++i)
			for (int j = i + 1; j < N; ++j)
				if (DistSq(worldVerts[i], worldVerts[j]) < proximitySq)
					uf.unite(i, j);

		// (b) connectivity pass – merge across shared triangle edges
		auto* data = static_cast<NiTriShapeData*>(shape->geomData);
		if (data->m_pusTriList)
		{
			for (int t = 0; t < data->GetNumTris(); ++t)
			{
				UInt16 i0 = data->m_pusTriList[t * 3 + 0];
				UInt16 i1 = data->m_pusTriList[t * 3 + 1];
				UInt16 i2 = data->m_pusTriList[t * 3 + 2];
				uf.unite(i0, i1);
				uf.unite(i1, i2);
			}
		}

		// (c) accumulate centroid per root
		std::unordered_map<int, std::pair<NiPoint3, int>> groups;
		for (int i = 0; i < N; ++i)
		{
			auto& [sum, cnt] = groups[uf.find(i)];
			sum.x += worldVerts[i].x;
			sum.y += worldVerts[i].y;
			sum.z += worldVerts[i].z;
			++cnt;
		}

		std::vector<NiPoint3> centroids;
		centroids.reserve(groups.size());
		for (auto& [root, sc] : groups)
		{
			auto& [sum, cnt] = sc;
			centroids.push_back({ sum.x / cnt, sum.y / cnt, sum.z / cnt });
		}
		return centroids;
	}

	void PlaceWindowLights(TESObjectREFR* buildingRef, NiTriShape* windowShape,
		TESForm* form,
		float nudgeOutward = 0.0f) // push light inside slightly
	{
		auto centroids = GetWindowCentroids2(windowShape);

	}

	struct GetInitPosREFR
	{

		static void __fastcall LinkFormHookREFR(TESObjectREFR* a_ref, void* edx)
		{

			ThisStdCall(originalAddressREFR, a_ref);
			if (g_processedRefs.contains(a_ref->refID))
				return;
			NiNode* node = a_ref->GetNiNode();
			if (!node)
				return;
			NiTriShape* tri = CheckNodes(node, "GlassWindow");
			if (tri)
			{
				NiPoint3 refPos(
					a_ref->posX,
					a_ref->posY,
					a_ref->posZ
				);
				TESForm* form = LookupFormByID(0x272EA);
				GroupAndSpawnLights(a_ref, form, tri);
			}
			g_processedRefs.insert(a_ref->refID);
		}
		static inline std::uint32_t originalAddressREFR;

		static void Install()
		{
			originalAddressREFR = DetourVtable(0xA46DA4, reinterpret_cast<UInt32>(LinkFormHookREFR)); // kVtbl_TESObjectREFR_GetInitPosition
			_MESSAGE("Installed TESObjectREFR vtable hook");
		}
	};

	struct GetModelPathREFRImpl
	{
		static void __fastcall GetModelPathREFR(TESObjectREFR* a_ref, void* edx)
		{
			if (const auto base = a_ref->baseForm) {
				Manager::GetSingleton()->LoadFormsOnce();
				const auto& [swapBase, transformData] = Manager::GetSingleton()->GetSwapData(a_ref, base);
				if (swapBase && swapBase != base) {
					a_ref->baseForm = swapBase;
				}
				if (transformData != std::nullopt) {
					transformData->SetTransform(a_ref);
				}
			}
			ThisStdCall(originalAddressREFR, a_ref);
		}
		static inline std::uint32_t originalAddressREFR;

		static void Install()
		{
			originalAddressREFR = DetourVtable(0xA71160, reinterpret_cast<UInt32>(GetModelPathREFR)); // kVtbl_Creature_LinkForm
			_MESSAGE("Installed GetModelPath hook");
		}
	};

	// Credits to lStewieAl
	[[nodiscard]] __declspec(noinline) UInt32 __stdcall DetourVtable(UInt32 addr, UInt32 dst)
	{
		UInt32 originalFunction = *(UInt32*)addr;
		SafeWrite32(addr, dst);
		return originalFunction;
	}

	void Install()
	{
		if (!g_hooksInstalled)
		{
			_MESSAGE("-HOOKS-");
			GetInitPosREFR::Install();
			_MESSAGE("Installed all vtable hooks");
			g_hooksInstalled = true;
		 }

	}
}
