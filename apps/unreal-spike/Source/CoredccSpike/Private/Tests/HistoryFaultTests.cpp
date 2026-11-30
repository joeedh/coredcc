/*
 * The history half, finished (P6b step 8, docs/plans/2026-11-29-p6b-integration-spikes.md):
 * S12 to S16. Each test makes its own documents, and starts and ends with an empty buffer.
 */
#include "CoreMinimal.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Editor/Transactor.h"
#include "Misc/AutomationTest.h"
#include "ScopedTransaction.h"

#include "../CoredccDocument.h"
#include "../SpikeDoc.h"

#include "../CoredccIncludesBegin.h"
#include "coredcc/command/command.h"
#include "coredcc/scene/commands.h"
#include "coredcc/scene/transform.h"

#include "litestl/binding/binding.h"
#include "../CoredccIncludesEnd.h"

using namespace coredcc;

namespace
{
constexpr EAutomationTestFlags kFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
namespace lbt = litestl::binding::types;

UTransBuffer* Buffer()
{
	return CastChecked<UTransBuffer>(GEditor->Trans);
}

void ResetBuffer()
{
	GEditor->Trans->Reset(FText::FromString(TEXT("coredcc spike")));
}

bool Near(const FVector& A, const FVector& B)
{
	return A.Equals(B, 1e-9);
}

/* What the flaky command does wrong, and how many times its slots ran. */
struct FFlakyState
{
	bool bFailUndo = false;
	bool bFailRedo = false;
	bool bFailFinish = false;
	int32 Value = 0;
};
FFlakyState GFlaky;

/* Adds 1 to GFlaky.Value; its undo, redo or finishInteractive fail when told to. */
struct FFlaky
{
	Status canRun(Context&) const { return Status(); }
	Status exec(Context&)
	{
		GFlaky.Value++;
		return Status();
	}
	void undo(Context& Ctx)
	{
		if (GFlaky.bFailUndo)
		{
			Ctx.runtime().setStickyError(Status::error(StatusCode::Internal, "flaky undo"));
			return;
		}
		GFlaky.Value--;
	}
	Status redo(Context&)
	{
		if (GFlaky.bFailRedo) return Status::error(StatusCode::Internal, "flaky redo");
		GFlaky.Value++;
		return Status();
	}
	Status finishInteractive(Context&)
	{
		return GFlaky.bFailFinish ? Status::error(StatusCode::Internal, "flaky finish") : Status();
	}
	uint64_t byteSize() const { return 8; }
	void discard() {}
	static lbt::Struct<FFlaky>* defineBindings()
	{
		auto* St = new lbt::Struct<FFlaky>("spike::FFlaky", sizeof(FFlaky));
		BIND_STRUCT_METHOD(St, canRun, MARGS("ctx"));
		BIND_STRUCT_METHOD(St, exec, MARGS("ctx"));
		BIND_STRUCT_METHOD(St, undo, MARGS("ctx"));
		BIND_STRUCT_METHOD(St, redo, MARGS("ctx"));
		BIND_STRUCT_METHOD(St, finishInteractive, MARGS("ctx"));
		BIND_STRUCT_METHOD(St, byteSize, MARGS());
		BIND_STRUCT_METHOD(St, discard, MARGS());
		return St;
	}
};

void AddFlaky(FSpikeDoc& D)
{
	GFlaky = FFlakyState();
	addNativeCommand<FFlaky>(*D.Rt, CommandDef("spike.flaky")).status().ignore();
	addNativeCommand<FFlaky>(*D.Rt, CommandDef("spike.flakyDrag").flags(CommandFlags::Interactive)).status().ignore();
}

PropValue Move(double X, double Y, double Z)
{
	return PropValue::ofVec3(X, Y, Z);
}
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoredccS12, "Coredcc.History.S12 a failed undo or redo expires newer changes", kFlags)
bool FCoredccS12::RunTest(const FString&)
{
	AddExpectedErrorPlain(TEXT("flaky undo"), EAutomationExpectedErrorFlags::Contains, 1);
	AddExpectedErrorPlain(TEXT("flaky redo"), EAutomationExpectedErrorFlags::Contains, 1);
	ResetBuffer();
	{
		FSpikeDoc D;
		AddFlaky(D);
		const BlockHandle A = D.AddObject("a", 0, 0, 0);
		ResetBuffer();
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}}); /* A */
		D.Run("spike.flaky");                                           /* B */
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(0, 1, 0)}}); /* C */
		TestTrue(TEXT("UE undo of C"), GEditor->UndoTransaction());
		TestTrue(TEXT("C undone"), Near(D.Where(A), FVector(1, 0, 0)));
		GFlaky.bFailUndo = true;
		GEditor->UndoTransaction();
		TestFalse(TEXT("B's undo failed"), D.History->LastError.IsEmpty());
		TestEqual(TEXT("B and C expired, A is live"), D.History->LiveChanges(), 1);
		GFlaky.bFailUndo = false;
		GEditor->RedoTransaction();
		GEditor->RedoTransaction();
		TestTrue(TEXT("UE's redo redoes nothing of coredcc's"), Near(D.Where(A), FVector(1, 0, 0)) && GFlaky.Value == 1);
	}
	ResetBuffer();
	{
		FSpikeDoc D;
		AddFlaky(D);
		const BlockHandle A = D.AddObject("a", 0, 0, 0);
		ResetBuffer();
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}});
		D.Run("spike.flaky");
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(0, 1, 0)}});
		GEditor->UndoTransaction();
		GEditor->UndoTransaction();
		TestEqual(TEXT("B undone"), GFlaky.Value, 0);
		GFlaky.bFailRedo = true;
		GEditor->RedoTransaction();
		TestFalse(TEXT("B's redo failed"), D.History->LastError.IsEmpty());
		TestEqual(TEXT("B and C expired"), D.History->LiveChanges(), 1);
		GFlaky.bFailRedo = false;
		GEditor->RedoTransaction();
		TestTrue(TEXT("C isn't redone over B"), Near(D.Where(A), FVector(1, 0, 0)));
	}
	ResetBuffer();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoredccS13, "Coredcc.History.S13 two Libraries share UE's buffer", kFlags)
bool FCoredccS13::RunTest(const FString&)
{
	ResetBuffer();
	{
		FSpikeDoc DA;
		FSpikeDoc DB;
		const BlockHandle A = DA.AddObject("a", 0, 0, 0);
		const BlockHandle B = DB.AddObject("b", 0, 0, 0);
		ResetBuffer();
		DA.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}});
		DB.Run(kApplyObjectDeltaCommand, {{"vector", Move(2, 0, 0)}});
		const Status S = DA.Ex->undo(*DA.Ctx);
		AddInfo(FString::Printf(TEXT("A's undo with B's change on top: %hs"), S.message()));
		TestFalse(TEXT("A's undo refuses"), S.ok());
		TestTrue(TEXT("nothing changed"), Near(DA.Where(A), FVector(1, 0, 0)) && Near(DB.Where(B), FVector(2, 0, 0)));
		TestTrue(TEXT("UE's undo"), GEditor->UndoTransaction());
		TestTrue(TEXT("undid B's"), Near(DB.Where(B), FVector(0, 0, 0)) && Near(DA.Where(A), FVector(1, 0, 0)));
		TestTrue(TEXT("now A's undo is A's"), DA.Ex->undo(*DA.Ctx).ok());
		TestTrue(TEXT("A undone"), Near(DA.Where(A), FVector(0, 0, 0)));
		const Status R = DB.Ex->redo(*DB.Ctx);
		TestFalse(TEXT("B's redo with A's next refuses"), R.ok());
		TestTrue(TEXT("A's redo"), DA.Ex->redo(*DA.Ctx).ok());
		TestTrue(TEXT("B's redo"), DB.Ex->redo(*DB.Ctx).ok());
		TestTrue(TEXT("both redone"), Near(DA.Where(A), FVector(1, 0, 0)) && Near(DB.Where(B), FVector(2, 0, 0)));
	}
	ResetBuffer();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoredccS14, "Coredcc.History.S14 the Runtime goes before UE's buffer", kFlags)
bool FCoredccS14::RunTest(const FString&)
{
	ResetBuffer();
	{
		FSpikeDoc D;
		D.AddObject("a", 0, 0, 0);
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}});
		D.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}});
		GEditor->UndoTransaction();
	}
	TestTrue(TEXT("UE keeps the transactions"), Buffer()->GetQueueLength() > 0);
	GEditor->UndoTransaction();
	GEditor->RedoTransaction();
	GEditor->RedoTransaction();
	ResetBuffer();
	TestEqual(TEXT("no crash, an empty buffer"), Buffer()->GetQueueLength(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoredccS15, "Coredcc.History.S15 UE evicts transactions itself", kFlags)
bool FCoredccS15::RunTest(const FString&)
{
	ResetBuffer();
	UTransBuffer* B = Buffer();
	const SIZE_T Was = B->MaxMemory;
	{
		FSpikeDoc D;
		const BlockHandle A = D.AddObject("a", 0, 0, 0);
		ResetBuffer();
		B->MaxMemory = 1;
		for (int I = 0; I < 6; I++) D.Run(kApplyObjectDeltaCommand, {{"vector", Move(1, 0, 0)}});
		const int32 Discarded = D.History->DiscardCount();
		AddInfo(FString::Printf(TEXT("queue %d, live changes %d, discarded %d"), B->GetQueueLength(),
			D.History->LiveChanges(), Discarded));
		TestTrue(TEXT("UE evicted some, and their records were discarded"), Discarded > 0);
		TestTrue(TEXT("live changes are those UE keeps"), D.History->LiveChanges() <= B->GetQueueLength());
		TestTrue(TEXT("the last one undoes"), GEditor->UndoTransaction() && Near(D.Where(A), FVector(5, 0, 0)));
		B->MaxMemory = Was;
	}
	B->MaxMemory = Was;
	ResetBuffer();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCoredccS16, "Coredcc.History.S16 finishInteractive fails in the adapter's transaction", kFlags)
bool FCoredccS16::RunTest(const FString&)
{
	ResetBuffer();
	{
		FSpikeDoc D;
		AddFlaky(D);
		GFlaky.bFailFinish = true;
		const CommandDef* Def = D.Rt->ext<CommandRegistry>().find("spike.flakyDrag");
		GEditor->BeginTransaction(FText::FromString(TEXT("adapter")));
		TestTrue(TEXT("begin"), D.Ex->beginInteractive(*D.Ctx, *Def, Def->newInputs()).ok());
		TestEqual(TEXT("exec ran"), GFlaky.Value, 1);
		const Status S = D.Ex->commit(*D.Ctx);
		GEditor->EndTransaction();
		TestFalse(TEXT("commit fails"), S.ok());
		TestEqual(TEXT("cancelled: undone"), GFlaky.Value, 0);
		TestEqual(TEXT("no coredcc change stored"), D.History->LiveChanges(), 0);
		AddInfo(FString::Printf(TEXT("UE's queue after the empty transaction: %d"), Buffer()->GetQueueLength()));
		GEditor->UndoTransaction();
		TestEqual(TEXT("UE's undo of it does nothing of coredcc's"), GFlaky.Value, 0);
		/* And the same slot in finishInteractive working: one change. */
		GFlaky.bFailFinish = false;
		GEditor->BeginTransaction(FText::FromString(TEXT("adapter")));
		TestTrue(TEXT("begin"), D.Ex->beginInteractive(*D.Ctx, *Def, Def->newInputs()).ok());
		TestTrue(TEXT("commit"), D.Ex->commit(*D.Ctx).ok());
		GEditor->EndTransaction();
		TestEqual(TEXT("one change"), D.History->LiveChanges(), 1);
		GEditor->UndoTransaction();
		TestEqual(TEXT("undone"), GFlaky.Value, 0);
	}
	ResetBuffer();
	return true;
}
