// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "DuoArena.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SLeafWidget.h"

namespace Duo
{
using P = FVector2f;
static const FColor Gold(255,218,41), Ice(97,252,243), Ink(13,17,38), White(249,251,255);

static P Direction(float A) { return P(FMath::Cos(A), FMath::Sin(A)); }
static FColor Fade(FColor C, uint8 Alpha) { C.A = Alpha; return C; }

// A single Slate triangle batch for the sky, ships and effects. All positions are
// viewport-local until the final Slate transform. No textures or custom shaders.
class FArtwork
{
public:
	FArtwork(const FGeometry& G, float Time)
		: Size(G.GetLocalSize()), Transform(G.GetAccumulatedRenderTransform()), T(Time),
		  Unit(FMath::Min(Size.X / 690.f, Size.Y / 430.f))
	{
		Verts.Reserve(9500);
		Indices.Reserve(24000);
	}

	void Draw(const UDuoArena& Match, const P* Shown, FSlateWindowElementList& Out, int32 Layer)
	{
		Sky();
		const P Spark = Match.Spark() * Size;
		if (!Match.Winner())
		{
			Glow(Spark, Unit * 78, FColor(255,162,20,155));
			Ring(Spark, P(33,33)*Unit, 0, 0, 2*PI, Unit, Fade(Gold,110));
			for (int32 I=0; I<4; ++I)
				Ring(Spark, P(32,32)*Unit, 0, T + I*HALF_PI, .46f, Unit*2.5f, Gold);
			const float R = (26 + 2*FMath::Sin(T*4)) * Unit;
			Star(Spark, R, Gold);
			Star(Spark, R*.74f, FColor(255,255,225));
		}
		const float Age = float(FPlatformTime::Seconds() - Match.ChangedAt);
		if (Match.bLive && Age < .56f)
		{
			for (int32 I=0; I<26; ++I)
			{
				const P D = Direction(I*2.4f);
				const P At = Match.Burst * Size + D * (Unit*Age*(120 + I%5*24));
				Star(At, (1.f-Age/.56f)*Unit*7, I%2 ? Gold : White);
			}
		}
		if (Match.bLive) Pilot(Shown[1-Match.Local]*Size, Match.Local == 1, false);
		Pilot(Shown[Match.Local]*Size, Match.Local == 0, true);
		const auto& Brush = *FCoreStyle::Get().GetBrush(TEXT("WhiteBrush"));
		const auto Handle = FSlateApplication::Get().GetRenderer()->GetResourceHandle(Brush, Size, 1.f);
		FSlateDrawElement::MakeCustomVerts(Out, Layer, Handle, Verts, Indices, nullptr, 0, 0);
	}

private:
	P Size;
	FSlateRenderTransform Transform;
	float T, Unit;
	TArray<FSlateVertex> Verts;
	TArray<SlateIndex> Indices;

	int32 Vertex(P Point, FColor Color)
	{
		return Verts.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(Transform, Point, P(.5f,.5f), Color));
	}
	void Face(int32 A, int32 B, int32 C)
	{
		Indices.Add(A); Indices.Add(B); Indices.Add(C);
	}
	void Triangle(P A, P B, P C, FColor Fill)
	{
		const int32 N = Vertex(A,Fill);
		Vertex(B,Fill); Vertex(C,Fill);
		Face(N,N+1,N+2);
	}
	void Quad(P A, P B, P C, P D, FColor Top, FColor Bottom)
	{
		const int32 N = Vertex(A,Top);
		Vertex(B,Top); Vertex(C,Bottom); Vertex(D,Bottom);
		Face(N,N+1,N+2); Face(N,N+2,N+3);
	}
	void Line(P A, P B, float Width, FColor Color)
	{
		const P Dir = (B-A).GetSafeNormal();
		const P N = P(-Dir.Y,Dir.X)*(.5f*Width);
		Quad(A-N,B-N,B+N,A+N,Color,Color);
	}
	void Oval(P Center, P Radius, FColor Core, FColor Edge, int32 Steps=28, P Light=P(0,0))
	{
		const int32 N = Vertex(Center+Light*Radius,Core);
		for (int32 I=0; I<Steps; ++I) Vertex(Center+Direction(2*PI*I/Steps)*Radius, Edge);
		for (int32 I=0; I<Steps; ++I) Face(N,N+1+I,N+1+(I+1)%Steps);
	}
	void Glow(P Center, float Radius, FColor Color)
	{
		Oval(Center, P(Radius,Radius), Color, Fade(Color,0));
	}
	void Star(P Center, float Radius, FColor Fill)
	{
		const float Core = Radius*.22f;
		for (int32 X : {-1,1})
			for (int32 Y : {-1,1})
			{
				const P Corner = Center + P(X*Core,Y*Core);
				Triangle(Center,Corner,Center+P(X*Radius,0),Fill);
				Triangle(Center,Corner,Center+P(0,Y*Radius),Fill);
			}
	}
	void Ring(P Center, P Radius, float Tilt, float Start, float Length, float Width, FColor Color)
	{
		const P Axis = Direction(Tilt), Normal(-Axis.Y,Axis.X);
		const int32 Steps = FMath::CeilToInt(Length*16.f);
		for (int32 I=0; I<=Steps; ++I)
		{
			const P D = Direction(Start + Length*I/Steps);
			const P At = Center + Axis*(D.X*Radius.X) + Normal*(D.Y*Radius.Y);
			const P Edge = (Axis*(D.X*Radius.Y)+Normal*(D.Y*Radius.X)).GetSafeNormal()*(Width*.5f);
			const int32 N = Vertex(At-Edge,Color);
			Vertex(At+Edge,Color);
			if (I>0) { Face(N-2,N-1,N); Face(N,N-1,N+1); }
		}
	}
	void Planet(P Center, float R, float Tilt, FColor Light, FColor Shadow)
	{
		Glow(Center, R*1.95f, Fade(Light,52));
		auto Rings = [&](float Start)
		{
			Ring(Center,P(1.95f,.415f)*R,Tilt,Start,PI,R*.014f,Fade(Light,195));
			Ring(Center,P(1.74f,.368f)*R,Tilt,Start,PI,R*.094f,Fade(Light,155));
			Ring(Center,P(1.53f,.31f)*R,Tilt,Start,PI,R*.022f,Fade(Light,195));
		};
		Rings(PI);
		Oval(Center,P(R,R),Light,Shadow,92,P(-.42f,-.79f));
		Ring(Center,P(R,R),0,0,PI*2,Unit,Fade(Light,155));
		// Project bands of latitude onto the disk along its tilted equator.
		const P Axis = Direction(Tilt), Down(-Axis.Y,Axis.X);
		for (float Y : {-.85f,-.71f,-.63f,-.59f,-.27f,-.18f,.31f,.4f,.68f})
		{
			const float X = FMath::Sqrt(1-Y*Y);
			P Prev = Center + (Down*Y - Axis*X)*R;
			for (int32 I=1; I<=30; ++I)
			{
				const float S = (I-15)/15.f;
				const P At = Center + (Axis*(S*X)+Down*(Y+.12f*(1-S*S)))*R;
				Line(Prev,At,Y==-.27f ? R*.08f : R*.018f,Fade(Light,28));
				Prev = At;
			}
		}
		Rings(0);
	}
	void Sky()
	{
		Quad(P(0,0),P(Size.X,0),Size,P(0,Size.Y),FColor(9,15,44),FColor(20,25,68));
		Glow(Size*P(.24f,.45f),Size.X*.58f,FColor(58,34,112,206));
		Glow(Size*P(.89f,.45f),Size.X*.54f,FColor(11,70,111,200));
		FRandomStream Random(910);
		for (int32 I=0; I<460; ++I)
		{
			const float X=Random.FRand(), Y=Random.FRand(), Radius=Unit*(.36f+Random.FRand()*.77f);
			const P At = P(X,Y)*Size;
			const FColor Color(180,216,255,uint8(120+85*FMath::Sin(T*1.8f+I)));
			if (I<30) Star(At,Radius*6,Color);
			else Quad(At+P(-Radius,0),At+P(0,-Radius),At+P(Radius,0),At+P(0,Radius),Color,Color);
		}
		for (float R : {.43f,.57f,.72f})
			Ring(Size*.51f,Size*P(R,R*.65f),-.38f,0,2*PI,Unit,FColor(125,190,255,43));
		Planet(Size*P(.86f,.1f),Unit*84,-.35f,FColor(93,201,253),FColor(18,36,77));
		Planet(Size*P(.05f,.98f),Unit*106,.29f,FColor(163,119,255),FColor(40,26,87));
		const P Moon = Size*P(.17f,.21f);
		Glow(Moon,Unit*26,FColor(148,130,255,100));
		Oval(Moon,P(8,8)*Unit,FColor(206,187,255),FColor(74,54,166),28,P(-.6f,-.5f));
		Quad(P(0,0),P(Size.X,0),P(Size.X,Size.Y*.18f),P(0,Size.Y*.18f),FColor(3,8,24,185),FColor(3,8,24,0));
	}
	void Pilot(P Center, bool bGold, bool bLocal)
	{
		const FColor Tint=bGold ? Gold : Ice;
		const FColor Hull=bGold ? FColor(246,140,38) : FColor(28,148,183);
		const FColor Fur=bGold ? FColor(255,169,82) : FColor(236,245,255);
		const FColor Stripe=bGold ? FColor(195,92,29) : FColor(123,152,188);
		const FColor Pink(255,124,145);
		Center.Y += FMath::Sin(T*3+(bGold ? 0 : 2))*Unit*2.7f;
		auto At = [&](float X,float Y) { return Center+P(bGold ? X : -X,Y)*Unit; };
		auto Disk = [&](float X,float Y,float W,float H,FColor C)
		{
			Oval(At(X,Y),P(W,H)*Unit,C,C,W>12 ? 44 : 16);
		};
		Glow(Center,Unit*81,Fade(Tint,65));
		for (int32 I=0; I<18; ++I)
		{
			const float D = FMath::Fmod(T*39+I*6,108.f);
			Disk(-32-D,14+FMath::Sin(I*1.6f)*8,4.f-D/29,1.4f,Fade(Tint,uint8(238-D*2)));
		}
		Disk(0,18,31,15,Tint); Disk(0,17,30,14,Ink); Disk(0,29,14,3,Tint);
		Disk(0,12,44,13,Ink); Disk(0,12,42,11,Hull); Disk(0,9,38,8,Tint);
		Disk(0,-5,32,32,FColor(201,247,255));
		Oval(At(0,-5),P(30,30)*Unit,FColor(66,145,183),FColor(14,47,83),50,P(-.55f,-.65f));
		for (float Side : {-1.f,1.f})
			Triangle(At(1*Side,-16),At(23*Side,-29),At(24*Side,3),Ink);
		Disk(0,-2,26,20,Ink);
		for (float Side : {-1.f,1.f})
		{
			Triangle(At(5*Side,-16),At(21*Side,-25),At(21*Side,0),Fur);
			Triangle(At(12*Side,-16),At(19*Side,-22),At(19*Side,-10),Pink);
		}
		Disk(0,-2,24,17.8f,Fur);
		for (float Side : {-1.f,1.f})
		{
			Triangle(At(3*Side,-19),At(7*Side,-12),At(9*Side,-18),Stripe);
			Line(At(20*Side,0),At(29*Side,-3),1.6f*Unit,Ink);
			Line(At(20*Side,4),At(29*Side,5),1.6f*Unit,Ink);
		}
		Disk(3,6,14,7,FColor(255,244,218));
		for (float X : {-7.f,13.f})
		{
			Disk(X,-3,4,5,Ink); Disk(X+1,-5,1.45f,1.45f,White); Disk(X*1.46f,3,3,1.8f,Pink);
		}
		Triangle(At(0,1),At(6,1),At(3,5),Ink);
		for (float Side : {-1.f,1.f})
		{
			Line(At(3,4),At(3+3*Side,6),1.5f*Unit,Ink);
			Line(At(3+3*Side,6),At(3+5*Side,4),1.5f*Unit,Ink);
		}
		Ring(At(0,-5),P(28,28)*Unit,0,PI+.36f,.61f,3*Unit,Fade(White,184));
		Disk(0,17,43,8,Ink); Disk(0,17,41,6,Tint);
		for (int32 I=-2; I<=2; ++I)
		{
			Disk(15*I,17,4,3.8f,Ink); Disk(15*I,17,2.4f,2.4f,White);
		}
		if (bLocal)
		{
			Triangle(At(-10,-56),At(10,-56),At(0,-44),Ink);
			Triangle(At(-7,-55),At(7,-55),At(0,-47),Tint);
		}
	}
};

class SDuoField final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SDuoField) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, UDuoArena* InMatch)
	{
		Match = InMatch;
		ForceVolatile(true);
	}
	FVector2D ComputeDesiredSize(float) const override { return FVector2D(640,400); }
	bool SupportsKeyboardFocus() const override { return true; }
	FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override
	{
		Point(G,E);
		return FReply::Handled().CaptureMouse(SharedThis(this)).SetUserFocus(SharedThis(this));
	}
	FReply OnMouseMove(const FGeometry& G, const FPointerEvent& E) override
	{
		if (!HasMouseCapture()) return FReply::Unhandled();
		Point(G,E);
		return FReply::Handled();
	}
	FReply OnMouseButtonUp(const FGeometry& G, const FPointerEvent& E) override
	{
		Point(G,E);
		return FReply::Handled().ReleaseMouseCapture();
	}
	FReply OnTouchStarted(const FGeometry& G, const FPointerEvent& E) override { return OnMouseButtonDown(G,E); }
	FReply OnTouchMoved(const FGeometry& G, const FPointerEvent& E) override { Point(G,E); return FReply::Handled(); }
	FReply OnTouchEnded(const FGeometry& G, const FPointerEvent& E) override { return OnMouseButtonUp(G,E); }

	FReply OnKeyDown(const FGeometry&, const FKeyEvent& E) override
	{
		const auto& Key = E.GetKey();
		if (Key!=EKeys::A && Key!=EKeys::W && Key!=EKeys::S && Key!=EKeys::D &&
			Key!=EKeys::Left && Key!=EKeys::Up && Key!=EKeys::Right && Key!=EKeys::Down) return FReply::Unhandled();
		Held.Add(Key);
		return FReply::Handled();
	}
	FReply OnKeyUp(const FGeometry&, const FKeyEvent& E) override
	{
		return Held.Remove(E.GetKey()) ? FReply::Handled() : FReply::Unhandled();
	}
	void OnFocusLost(const FFocusEvent& E) override { Held.Reset(); SLeafWidget::OnFocusLost(E); }

	void Tick(const FGeometry&, double, float Delta) override
	{
		UDuoArena* Game = Match.Get();
		if (!Game) return;
		if (Held.Num())
		{
			auto Down = [&](FKey A,FKey B) { return Held.Contains(A) || Held.Contains(B) ? 1.f : 0.f; };
			P Dir(Down(EKeys::D,EKeys::Right)-Down(EKeys::A,EKeys::Left),
				Down(EKeys::S,EKeys::Down)-Down(EKeys::W,EKeys::Up));
			Game->AimAt(Game->Aim + Dir.GetSafeNormal() * P(1,1.5f) * FMath::Min(Delta,.08f));
		}
		for (int32 I=0; I<2; ++I)
		{
			if (I == Game->Local && (!Game->bLive || I == 1))
				Shown[I] = Game->AdvanceLocal(Delta);
			else
				Shown[I] += (Game->Ships[I]-Shown[I])*FMath::Min(1.f,Delta*27.f);
		}
	}

	int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out,
		int32 Layer, const FWidgetStyle&, bool) const override
	{
		UDuoArena* Game = Match.Get();
		if (!Game) return Layer;
		const P Size(G.GetLocalSize());
		if (Size.X < 1 || Size.Y < 1) return Layer;
		const float Time = float(FMath::Fmod(FPlatformTime::Seconds(), 3600.0));
		FArtwork(G,Time).Draw(*Game,Shown,Out,Layer);
		const float Scale = FMath::Min(Size.X/690,Size.Y/430);
		auto Text = [&](const FString& Label, float X, float Y, float Align, float Points, FColor Color)
		{
			const auto Font = FCoreStyle::GetDefaultFontStyle(TEXT("Bold"),FMath::Max(8,FMath::RoundToInt(Points*Scale)));
			const P Extent(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Label,Font));
			const P Pos = Size * P(X,Y) - Extent * P(Align,.5f);
			FSlateDrawElement::MakeText(Out,Layer+1,G.ToPaintGeometry(Extent,FSlateLayoutTransform(Pos)),
				Label,Font,ESlateDrawEffect::None,FLinearColor::FromSRGBColor(Color));
		};
		const int32 Local = Game->Local;
		Text(Local == 0 ? TEXT("YOU") : TEXT("PEER"),.032f,.066f,0,12,Gold);
		Text(FString::FromInt(Game->Score(0)),.153f,.066f,.5f,19,White);
		Text(!Game->bLive ? TEXT("PLAYER 2") : Local == 1 ? TEXT("YOU") : TEXT("PEER"),.968f,.066f,1,12,Ice);
		Text(FString::FromInt(Game->Score(1)),.795f,.066f,.5f,19,White);
		const int32 Won = Game->Winner();
		Text(!Game->bLive ? TEXT("FREE FLIGHT") : Won ? (Won==Local+1 ? TEXT("YOU WIN!") : TEXT("PEER WINS!")) :
			TEXT("FIRST TO 5"), .5f,.066f,.5f,12,Won ? Gold : White);
		if (Won && Game->bLive)
			Text(Won==Local+1 ? TEXT("YOU WIN!") : TEXT("PEER WINS!"),.5f,.48f,.5f,36,Won==1 ? Gold : Ice);
		Game->bPainted = true;
		return Layer+1;
	}

private:
	void Point(const FGeometry& G, const FPointerEvent& E)
	{
		if (auto* Game = Match.Get())
			Game->AimAt(P(G.AbsoluteToLocal(E.GetScreenSpacePosition())) / P(G.GetLocalSize()));
	}
	TWeakObjectPtr<UDuoArena> Match;
	TSet<FKey> Held;
	P Shown[2] = {{.23f,.55f},{.77f,.55f}};
};
}

TSharedRef<SWidget> MakeDuoView(UDuoArena& Match)
{
	return SNew(Duo::SDuoField,&Match);
}
