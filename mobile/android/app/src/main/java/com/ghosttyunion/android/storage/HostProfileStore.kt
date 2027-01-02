package com.ghosttyunion.android.storage

import com.ghosttyunion.android.model.PairedHostProfile

interface HostProfileStore {
    fun loadProfiles(): Result<List<PairedHostProfile>>
    fun saveProfile(profile: PairedHostProfile): Result<Unit>
    fun updateDirectEndpoint(hostId: String, directEndpoint: String): Result<Unit>
    fun removeProfile(hostId: String): Result<Unit>
}
